// ============================================================================
// BFI Presenter (Vulkan)  --  implicit Vulkan layer + ReShade add-on; version: BFI_VERSION below
//
// Copyright (C) 2026 artzox -- https://github.com/artzox/BFI-Presenter
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Presenter-clocked black frame insertion for Vulkan games (and DirectX 9-11
// games through DXVK). Same idea as the Direct3D 12 add-on:
//
//   * The layer sits between ReShade and the driver. It gives the game (and
//     ReShade above it) a swap chain of stand-in images; every game present
//     copies the finished image (with ReShade's effects already applied) into
//     a small staging ring.
//   * A presenter thread owns the real swap chain. Once per display refresh
//     (at vblank) it draws the newest staged frame through the BFI / Variable
//     MPRT shader into a real image and presents it on the layer's own queue,
//     so the strobe never depends on the game's frame timing.
//   * When ReShade is in the process the layer registers itself as a ReShade
//     add-on, so its settings window appears in the ReShade overlay.
//
// The layer does nothing unless BFIPresenter.ini is next to the game's exe.
//
// Hotkeys: Ctrl+Shift+B toggle BFI, Ctrl+Shift+M method, Ctrl+Shift+R reload ini, Ctrl+Shift+O rebuild the swap chain (Vulkan)
// ============================================================================
#define VK_NO_PROTOTYPES
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <sys/stat.h>
#include <windows.h>
#include <dxgi1_4.h>
#define VK_USE_PLATFORM_WIN32_KHR
#define BFI_EXPORT extern "C" __declspec(dllexport)
#else
#include <unistd.h>
#include <dlfcn.h>
#include <limits.h>
#define BFI_EXPORT extern "C" __attribute__((visibility("default")))
#endif
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "shaders_spv.h"
#include "../common/bfi_warpclock.h"
   // frame warp: how far ahead each strobe cycle shows its frame (shared with DX)
#include "../common/bfi_inlinehook.h"  // x64 inline hooks (DLSS calls for the game's motion; shared with DX)
struct Swapchain; struct DeviceData;
namespace gvk { static void Tick(double t); static int State(); static bool Letterboxed(); static void TuneTextNow(char *w, size_t n); static void ScaleTextNow(char *w, size_t n); }
// 1.0.60: the HUD capture (vulkan/bfi_hudcap_vk.h) -- the copies before and after the game's HUD for the motion pass
namespace hcv { static bool Views(VkImageView *after, VkImageView *before, bool *layer); static void AtPresent(VkExtent2D ext); }

#define BFI_VERSION "1.0.80-t29"
#include <atomic>
// ReShade's own window open (as DX 1.0.49): only then is frame warp's still test run on the finished frames as well
static std::atomic<bool> g_rsOverlayOpen{false};
static bool g_ipSplatLogged = false;   // frame interpolation pushed forward (1.0.54 test): logged once
static const char *kLayerName = "VK_LAYER_BFI_presenter";

// ---------------------------------------------------------------- platform
static double Now()
{
    using namespace std::chrono;
    static const steady_clock::time_point t0 = steady_clock::now();
    return duration<double>(steady_clock::now() - t0).count();
}
static void SleepSec(double s)
{
    if (s > 0.0) std::this_thread::sleep_for(std::chrono::duration<double>(s));
}
// Sub-millisecond sleeps: a high-resolution waitable timer (Windows) for most
// of it, a spin for the last 0.3 ms. Used by just-in-time release.
static void SleepUntil(double target)
{
#ifdef _WIN32
    thread_local HANDLE timer = nullptr;
    if (!timer) timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    const double left = target - Now();
    if (left > 0.0004 && timer)
    {
        LARGE_INTEGER due;
        due.QuadPart = -(LONGLONG)((left - 0.0003) * 1e7);
        if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 50);
    }
#else
    const double left = target - Now();
    if (left > 0.0004) std::this_thread::sleep_for(std::chrono::duration<double>(left - 0.0003));
#endif
    while (Now() < target) std::this_thread::yield();
}

// 1.0.73: the frame rate cap (cap 6) -- the game held after its present to a frame rate of its own, as a frame limiter
// does (45 or 50 fps, between the whole-refresh caps). t3: where the rate is a simple fraction of the strobe cycle (30 or
// 40 fps on a 60 Hz strobe: 2 and 1.5 cycles) each release is placed on that fraction of the presenter's strobe cycle:
// on the PC's clock alone the release drifted through the cycle and the frames crossed the lit refresh's pick every so
// often (Vulkan t2, 40 fps: 1-2-1-2 broke into 1-1 or 2-2 for 16% of the frames, 30 fps: 1-3 pairs; seen as stutter
// with frame warp and interpolation). Other rates stay on the PC's clock. Returns the time held (s).
static std::atomic<int> g_fpsCapShiftUs{0};   // move the frame rate cap's release by this much (- earlier), taken once
static std::atomic<int> g_fpsCapGrid{0};      // steps per strobe cycle the release is placed on (0 = the PC's clock)
static double FpsCapWait(float fps, Swapchain *g);
static void SleepShort(double s) { SleepUntil(Now() + s); }
static std::string g_exeDir;     // with trailing separator
static std::string g_outDir;     // logs: the folder of BFIPresenter.ini
static std::string g_exeName;
static void FindExe()
{
    char p[4096] = {};
#ifdef _WIN32
    GetModuleFileNameA(nullptr, p, sizeof(p));
    const char *sep = "\\/";
#else
    ssize_t n = readlink("/proc/self/exe", p, sizeof(p) - 1);
    if (n > 0) p[n] = 0;
    const char *sep = "/";
#endif
    std::string s = p;
    size_t k = s.find_last_of(sep);
    g_exeDir  = (k == std::string::npos) ? std::string() : s.substr(0, k + 1);
    g_exeName = (k == std::string::npos) ? s : s.substr(k + 1);
}

// ---------------------------------------------------------------- logging
static std::mutex g_logLock;
static FILE      *g_logFile = nullptr;
static void Log(const char *lvl, const char *fmt, ...)
{
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    std::lock_guard<std::mutex> l(g_logLock);
    if (!g_logFile)
    {
        std::string path = (g_outDir.empty() ? g_exeDir : g_outDir) + "BFIPresenterVK.log";
        g_logFile = fopen(path.c_str(), "w");
        if (!g_logFile) return;
        fprintf(g_logFile, "BFI Presenter (Vulkan layer) v" BFI_VERSION " -- %s\n", g_exeName.c_str());
    }
    fprintf(g_logFile, "%10.3f %s %s\n", Now(), lvl, msg);
    fflush(g_logFile);
}
#define LOGI(...) Log("INFO ", __VA_ARGS__)
#define LOGW(...) Log("WARN ", __VA_ARGS__)
#ifdef _WIN32
#include "../common/bfi_inisync.h"
#include "../common/bfi_syscheck.h"
#include "../common/bfi_gpuload.h"
#include "../common/bfi_vram.h"
#include "../common/bfi_clockdrift.h"
#include "../common/bfi_inputease.h"   // FrameWarpInputEase (as DX 1.0.64): the controller and mouse
namespace Osd { inline void FramePush(double tNowSec); inline void AddSecond(int, int, int, double); inline void ResetTotals(double);
                inline float drawnRect[4] = {}; inline std::atomic<double> drawnT{0.0}; }   // common/bfi_osd.h (included with ImGui further down)
static SysCheck g_sysCheck;      // power plan, GPUs, displays (checked on the window watch thread)
static std::atomic<float> g_autoFps{0.0f};
static std::atomic<bool> g_autoTop{false};   // t15: the automatic frame rate cap is at the strobe rate -- the game is capped as one frame per strobe cycle   // 1.0.74: the automatic frame rate cap's rate, held on the game's thread (0: the slider's)
static GpuLoad  g_gpuLoad;       // how busy the GPU is (1.0.57, as DX; read on the window watch thread)
#endif
#define LOGE(...) Log("ERROR", __VA_ARGS__)

// ---------------------------------------------------------------- ini (portable, [BFI] section)
static std::string g_iniPath;
static bool IEq(const std::string &a, const std::string &b)
{
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
    return true;
}
static std::map<std::string, std::string> ReadIni()
{
    std::map<std::string, std::string> kv;
    FILE *f = fopen(g_iniPath.c_str(), "r");
    if (!f) return kv;
    char line[512];
    bool inBfi = false;
    while (fgets(line, sizeof(line), f))
    {
        std::string s = line;
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
        size_t b = s.find_first_not_of(" \t");
        if (b == std::string::npos) continue;
        s = s.substr(b);
        if (s[0] == ';' || s[0] == '#') continue;
        if (s[0] == '[') { inBfi = (s.substr(0, 5) == "[BFI]" || s.substr(0, 5) == "[bfi]"); continue; }
        if (!inBfi) continue;
        size_t eq = s.find('=');
        if (eq == std::string::npos) continue;
        std::string k = s.substr(0, eq), v = s.substr(eq + 1);
        while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
        size_t vb = v.find_first_not_of(" \t");
        v = vb == std::string::npos ? std::string() : v.substr(vb);
        size_t sc = v.find(';');                       // trailing comment
        if (sc != std::string::npos) { v = v.substr(0, sc); while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.pop_back(); }
        std::string kl = k;
        for (char &c : kl) c = (char)tolower((unsigned char)c);
        kv[kl] = v;
    }
    fclose(f);
    return kv;
}
// Rewrites the given keys in [BFI], keeping every other line (and comments).
[[maybe_unused]] static bool WriteIni(const std::vector<std::pair<std::string, std::string>> &keys, bool onlyMissing)
{
    std::vector<std::string> lines;
    if (FILE *f = fopen(g_iniPath.c_str(), "r"))
    {
        char line[512];
        while (fgets(line, sizeof(line), f))
        {
            std::string s = line;
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
            lines.push_back(s);
        }
        fclose(f);
    }
    std::vector<bool> done(keys.size(), false);
    int bfiStart = -1, bfiEnd = -1;
    bool inBfi = false;
    for (size_t i = 0; i < lines.size(); i++)
    {
        std::string t = lines[i];
        size_t b = t.find_first_not_of(" \t");
        if (b == std::string::npos) continue;
        t = t.substr(b);
        if (t[0] == '[')
        {
            if (inBfi) bfiEnd = (int)i;
            inBfi = (t.substr(0, 5) == "[BFI]" || t.substr(0, 5) == "[bfi]");
            if (inBfi) { bfiStart = (int)i; bfiEnd = -1; }
            continue;
        }
        if (!inBfi || t[0] == ';' || t[0] == '#') continue;
        size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        std::string k = t.substr(0, eq);
        while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
        for (size_t j = 0; j < keys.size(); j++)
            if (!done[j] && IEq(k, keys[j].first))
            {
                if (!onlyMissing) lines[i] = keys[j].first + "=" + keys[j].second;
                done[j] = true;
            }
    }
    if (bfiStart < 0) { lines.push_back("[BFI]"); bfiStart = (int)lines.size() - 1; bfiEnd = -1; }
    std::vector<std::string> add;
    for (size_t j = 0; j < keys.size(); j++)
        if (!done[j]) add.push_back(keys[j].first + "=" + keys[j].second);
    if (bfiEnd < 0) bfiEnd = (int)lines.size();
    // insert before trailing blank lines of the section
    int at = bfiEnd;
    while (at - 1 > bfiStart && lines[at - 1].find_first_not_of(" \t") == std::string::npos) at--;
    lines.insert(lines.begin() + at, add.begin(), add.end());
    // written beside it and moved into place: never a half-written file (e.g. a full disk)
    const std::string tmp = g_iniPath + ".tmp";
    bool ok = false;
    if (FILE *f = fopen(tmp.c_str(), "w"))
    {
        ok = true;
        for (auto &l : lines) ok = fprintf(f, "%s\n", l.c_str()) >= 0 && ok;
        ok = fclose(f) == 0 && ok;
        ok = ok && MoveFileExA(tmp.c_str(), g_iniPath.c_str(), MOVEFILE_REPLACE_EXISTING);
        if (!ok) DeleteFileA(tmp.c_str());
    }
    if (ok) return true;
    // no new file allowed in the folder: into the file itself, as before 1.0.77
    FILE *f = fopen(g_iniPath.c_str(), "w");
    if (!f) return false;
    for (auto &l : lines) fprintf(f, "%s\n", l.c_str());
    fclose(f);
    return true;
}

// ---------------------------------------------------------------- settings
// Same keys as the Direct3D 12 add-on, so one BFIPresenter.ini works for both.
// Edge dilation's reach in the motion pass's flags, in half texels (up to 10 texels since 1.0.77: a fifth bit, away from the four before)
static const float kDilMax = 10.0f;
static uint32_t DilBits(float reach) { const uint32_t h = (uint32_t)std::lround(std::max(0.0f, std::min(kDilMax + 1.0f, reach)) * 2.0f); return (h & 15u) << 4 | ((h & 16u) != 0 ? 4096u : 0u); }
struct Settings
{
    int   enabled  = 1;       // 0 = passthrough (presenter still owns timing)
    int   method   = 1;       // 0 = BFI, 1 = Variable MPRT (brightness budget)
    int   frames   = 2;       // sub-frames per cycle (2 = 60 Hz strobe at 120 Hz)
    float gain     = 0.8f;    // average light kept; lit gain = frames x gain
    float dfloor   = 0.0f;    // dark frame floor, fraction of the signal
    int   sine     = 0;
    int   invert   = 0;
    int   rolloff  = 1;       // BFI highlight roll-off
    int   rolling  = 0;       // rolling scan: one band per sub-frame, rolling down the screen
    int   split    = 0;       // SplitCompare: one side of the screen without BFI, for comparison (idea: unrefined803, #111)
    int   splitSide = 0;      // 0 = the left side without BFI, 1 = the right side
    int   splitPos = 50;      // the seam, percent of the width from the left
    int   splitSeam = 0;      // soft seam width in pixels (0 = hard edge)
    int   autoReload = 1;     // AutoReloadIni (1.0.77): BFIPresenter.ini edited while the game runs is picked up within a second or two
    int   osd = 0;            // Osd: the in-game on-screen display (common/bfi_osd.h), Ctrl+Shift+F
    int   osdCorner = 1;      // OsdCorner: 0 top left, 1 top right, 2 bottom left, 3 bottom right
    int   osdGraph = 1;       // OsdGraph: frame-time graph
    int   osdLoads = 1;       // OsdLoads: CPU / GPU load
    float osdScale = 1.0f;    // OsdScale: text size
    int   frameWarp = 0;      // FrameWarp: a strobe cycle without a new game frame shows the last one moved ahead
                              // along the camera's motion instead of lit again (as in the DX add-on, v1.0.41)
    float warpMax = 1.0f;     // FrameWarpMaxAhead: never further ahead than this many game frames (0.25-1.5; 0.8 from 1.0.45 to 1.0.79)
    int   warpMinRate = 75;   // FrameWarpMinRate: only while the game makes at least this percent of the strobe rate (30-95)
    int   warpGame = 1;       // FrameWarpGameMotion (as DX 1.0.44): the game's own motion vectors and depth where it hands them to DLSS
    int   warpGameFg = 0;     // FrameWarpGameMotionWithFG: also while frame generation is on (edges double up on generated frames)
    float warpMaxGameFg = 0.10f;   // FrameWarpGameMotionMaxAheadFG: with the game's motion and frame generation, at most this many shown frames
    float warpSnapX = 0.0f, warpSnapY = 0.0f;   // FrameWarpSnapX / FrameWarpSnapY: moves rounded to whole steps of this many pixels
    int   warpMatch = 1;      // FrameWarpPictureMatch (as DX, 1.0.62 test)
    int   warpEdge = 0;       // FrameWarpEdge (as DX): the screen-edge strip of a moved flash: 0 faded, 1 mirrored, 2 repeated
    int   warpInterpTime = 1; // FrameWarpInterpolateByTime (1.0.53): even pacing by the frames' times, not their numbers
    int   crtHandoff = 0;     // CrtStandaloneHandoff (1.0.54 test, as DX 1.0.49): CRT-Standalone's mask, scanlines and glow drawn by
                              // the presenter after frame warp (bfi_crt_vk.h); read when the presenter starts
    int   warpInterpSplat = 0;  // FrameWarpInterpolateSplat (1.0.54 test, off by default: better in Uncharted, worse in Oblivion's hair): the newer frame's motion pushed forward to the moment shown
    int   warpInterpBoth = 1;   // FrameWarpInterpolateBoth (1.0.80, as DX): each place checked in both frames, and mixed from both where both show it
    int   warpHalf = 0;         // FrameWarpHalfway (1.0.80, as DX): between frame warp and interpolation -- half a frame later than Even pacing
    int   warpInterpDebug = 0;  // FrameWarpInterpolateDebug (1.0.54 test): tint -- magenta from the frame before, yellow searched
    int   hudCapture = 0;     // HudCapture (1.0.60 test, as DX): the HUD found from the game's own drawing -- the frame copied
                              // before and after it -- and held still by frame warp (vulkan/bfi_hudcap_vk.h); read at the game's start
    float warpGameScale = 1.0f;   // FrameWarpGameMotionScale (1.0.60, settings window): the game's vectors times this (a game whose
                                  // vectors claim more or less motion than the picture shows: in-between frames shrink and grow)
    int   hudCapTargets = 1;  // HudCaptureTargets (1.0.60 t4, ini only): the game's colour targets made copyable at every start,
                              // so HudCapture can be turned on while it runs (0: only when HudCapture is on at the start)
    int   warpLayerDebug = 0; // FrameWarpHudLayerDebug (1.0.60 test, as DX): what the HUD capture holds still, tinted green
    int   warpInterp = 0;     // FrameWarpInterpolate (as DX, 1.0.51): 0 off (move the last frame), 1 only the missing frames, 2 even pacing, 3 automatic
    int   warpEven = 0;       // FrameWarpEvenPacing (as DX): with the game's motion, every strobe cycle moved to where its motion is
    int   warpFgLag = 1;      // FrameWarpGameMotionFGLag (ini only, as DX): with frame generation, the vectors read where each point
                              // is in the rendered frame: 1 generated frames before the rendered one, -1 after it, 0 off
    int   warpStillPre = 1;   // FrameWarpStillBeforeEffects (1.0.48, as DX): what stands still is found in the frame from before
                              // ReShade's effects (made with the swap chain: a change takes effect when the game recreates it)
    float warpDilate = 1.0f;  // FrameWarpGameDilate (1.0.48, as DX): the game's vectors dilated by depth (half steps up to 5, 1.0.56)
    int   warpDilAuto = 0;    // FrameWarpGameDilateAuto (as DX 1.0.58 test)
    int   warpTune = 0;       // FrameWarpSelfTune (as DX 1.0.76 test): 1 measure only -- Edge dilation one texel less, as used and one
                              // more, each scored against the next game frame near moving depth edges; 2 and adjust it (kept per game)
    float warpTuneLean = 0.5f;// FrameWarpSelfTuneLean: with 2, this many depth texels less than where the scores are best
    int   warpShade = 0;      // FrameWarpKeepShadows (1.0.77 test, as DX): light and dark that stayed in place on moving ground isn't moved
    int   warpContact = 1;    // FrameWarpContactEdges (1.0.76 test): where a car or a foot meets the ground, Edge dilation only
                              // takes the motion of something clearly in front, and ground uncovered next to it stays in place
    int   warpScaleChk = 0;   // FrameWarpGameMotionScaleCheck (1.0.76 test, measure only): the game's vectors at 0.5, 0.667, 1, 1.5
                              // and 2 times each scored against the next game frame -- which scale the game's vectors need
    int   warpInputEase = 0;  // FrameWarpInputEase (as DX 1.0.64, test): the move eased off as soon as the sticks and the mouse go still
    float warpInputEaseMs = 60.0f;  // FrameWarpInputEaseMs: how quickly
    int   warpWholePx = 0;    // FrameWarpWholePixels (as DX 1.0.64, test): a moved pixel taken whole from the frame
    float warpZoom = 0.0f;    // FrameWarpZoom (as DX 1.0.75): the picture zoomed in by this many percent (0 = off) on every flash
    int   warpMeasFix = 0;    // FrameWarpMeasuredWhereWrong (1.0.75 test): with the game's motion, where it and the motion measured
                              // from the picture disagree, whichever lands on the same colours in the frame before is used
    int   warpVecDebug = 0;   // FrameWarpVectorsDebug (1.0.75 test, as DX): with FrameWarpMeasuredWhereWrong, tinted -- orange where
                              // the measured motion is used, yellow where the two disagree and the game's is kept
    int   warpEaseNoFg = 1;   // FrameWarpGameMotionEaseNoFG (as DX 1.0.45): the ease without frame generation too
    int   warpEase = 1;       // FrameWarpGameMotionEase (ini only, as DX): moves past the rendered frame ease off as the motion slows
    float warpEaseStr = 1.0f; // FrameWarpGameMotionEaseStrength (as DX 1.0.49): how hard, 0-3 (1 = as before)
    int   warpGuard = 1;      // FrameWarpGuard (ini only, as DX): filled repeats that keep making their refresh late are shown as they are
    int   warpPauseLb = 1;    // FrameWarpPauseCutscenes (as DX): no frame warp while a cutscene is letterboxed through DLSS
    int   dlssHooks = 1;      // DlssHooks: DLSS's Vulkan calls are hooked for the game's motion (0 = left alone)
    int   dlssLayout = 1;     // DlssInputLayout (ini only): the layout DLSS's inputs are in at its call (VkImageLayout, 1 = GENERAL)
    int   lcdSwap  = 0;       // LCD: shift the strobe by one refresh now and then (even cycles), so the lit
                              // refreshes alternate between the panel's + and - drive polarity (no image retention)
    int   lcdSwapSec = 5;    // seconds of full strobe between phase shifts (1-300)
    int   lcdGradual = 0;    // LCD saver mode: 0 Immediate (fade, shift, fade back), 1 Gradual (the lit window drifts slowly)
    int   lcdGradSec = 1000; // Gradual: seconds for the lit window to drift through the whole cycle (20-1200)
    int   lcdHoldSec = 120;  // Gradual at 2 frames: seconds held sharp between drifts (0 = drift continuously; 0-600)
    int   lcdDriftSec = 10;  // Gradual at 2 frames: seconds one drift to the other refresh takes (2-60)
    float rollSeam = 0.0f;    // blended zone between bands, fraction of the screen height
    float rollDecay = 0.2f;   // rolling scan phosphor decay, in sub-frames (0 = hard bands + seam)
    float knee     = 0.75f;
    float peakNits = 1400.0f; // display peak (HDR ceiling)
    int   output   = -1;      // -1 auto, 0 SDR, 1 scRGB, 2 HDR10
    int   autoCap  = 1;       // Refresh cap: one game frame per strobe cycle while the game can't hold the refresh rate
    int   learnPerGame = 1;      // LearnPerGame: the automatic frame cap starts from what it found for the game last time
    int   threadBoost = 1;       // PresenterThreadBoost: the presenter thread registered with MMCSS (applies at the next start)
    int   autoCapFrameStart = 1; // AutoCapAtFrameStart: the automatic frame cap times the game's frame start with a search across the strobe cycle
    int   reflexAtSleep = 1;  // ReflexLimitAtSleep (as DX): without frame generation, the automatic frame cap paces a Reflex game
                              // at its Reflex sleep instead of holding it in its present (1.0.45)
    int   reflexAlign = 1;    // ReflexAlign (as DX): that limit's frame start steered so frames are ready just before the lit pick
    int   learnReflex = 1;    // LearnReflexStart (as DX): the Reflex frame limit starts where it settled last time (with LearnPerGame)
    int   alignCoarse = 1;    // ReflexAlignCoarse: frames ready far ahead of the pick under the Reflex frame limit are moved closer once
    int   reflexOwn = 0;      // ReflexOwnLimit (test): the game's own Reflex frame limit is applied at its Reflex sleep (it was only taken out of the driver)
    int   fgReflexFix = 1;    // FrameGenReflexFix (as DX): the driver's low latency mode off while it holds frame generation back
    int   sleepGrid = 1;      // SleepLimitGrid: the frame limit at the game's Reflex sleep keeps its place in the strobe cycle
    int   fgDllCheck = 1;     // FrameGenDllCheck: a loaded frame generation DLL counts as frame generation (games without Reflex)
    int   gameCap  = 1;       // 0 off, 1 refresh rate, 2 half refresh, 3 quarter refresh,
                              // 4 one game frame per strobe cycle (refresh / Frames), 5 refresh / CapDivisor
    int   capDivisor = 3;    // cap 5: release the game every this many refreshes (1-8)
    float capFps = 45.0f;    // cap 6 (1.0.73): a frame rate of its own, held after the game's present (20-240)
    int   capFpsAuto = 0;    // CapFpsAuto (1.0.74, as DX): the highest rate on the strobe's ladder up to capFps that the game holds now
    int   pacingMode = 1;     // 0 smooth (every game frame once, in order), 1 lowest latency (newest)
    int   capJit   = 1;       // Half / Quarter cap: release just in time for the lit refresh
    int   laterRelease = 0;   // Refresh cap + Lowest latency: release just in time for the pick
    float laterReleaseMs = 1.5f; // just-in-time safety margin (widened automatically)
    int   maxAhead = 1;       // game may run this many frames ahead of the GPU (0 = no limit)
    int   smoothCatchUp = 0;  // Smooth: 1 = skip a frame when two have waited for 3 cycles (standing latency)
    int   autoAhead = 1;      // automatic: 1 frame ahead, 2 while the game keeps missing strobe cycles
    int   presBuffers = 3;    // real swap chain images (read when the swap chain is created)
    int   vkExclusive = 1;    // presenter's swap chain in exclusive fullscreen (VK_EXT_full_screen_exclusive); read at start
    int   vkAutoRecover = 1;  // presentation slowed for 3 s (a window covered the game, ReShade's menu): rebuild the swap chain
    int   ablGuard = 1;       // HDR: keep the lit refresh within the panel's full-screen budget
    int   ablColor = 1;       // AblGuardColor (as DX, 1.0.62): each area counted by its brightest channel
    int   ablBudget = 250;    // panel budget: average nits of a lit refresh after capping
    char  ablCurve[128] = {}; // AblCurve: the panel's window curve (area %:nits, e.g. "10:1400,25:600,50:400,100:250"); empty = from DisplayPeakNits and the budget
    int   hitchGuard = 1;     // show every refresh lit while refreshes are missed or the game stalls
    int   flashHints = 1;     // overlay: suggest the next step when refreshes keep being missed (flashes)
    int   hitchGapMs = 1000;  // no new game frame for this long counts as loading
    int   pacing   = 1;       // wait for vblank before each present
    int   queueAhead = 0;     // keep one extra refresh queued (covers a late draw; +1 refresh latency): 0 off, 1 on, 2 automatic (1.0.57, as DX)
    int   queueDark = 1;      // QueueDarkRefresh (as DX 1.0.43): the cycle's second refresh is drawn and queued right after the lit one
    int   log      = 0;
    int   ownQueue = 1;       // present on a queue of the layer's own (else share the game's)
    int   queuePriority = 2;  // PresenterQueuePriority (applies at the next start): 0 off, 1 high, 2 realtime if allowed else high --
                              // the presenter's GPU work on a compute queue of its own family at that global priority
    int   sdrToHdr = 1;       // SDR game + HDR display: present HDR10 so the lit refresh has headroom
    float sdrWhite = 200.0f;  // nits of SDR white in that mode (Windows' SDR content brightness)
    float sdrHiNits = 800.0f; // highlight expansion: SDR white highlights stretch to this (0 = off)
    float sdrKnee  = 0.65f;   // expansion starts at this SDR signal level (0..1, as the game outputs it)
    int   sdrGamma = 0;       // SdrGamma: decode the SDR picture with 0 the sRGB curve, 1 gamma 2.2, 2 gamma 2.4
    int   sdrMethod = 0;      // SdrHighlightMethod: highlights stretched by 0 the brightest channel, 1 luminance, 2 RenoFX HDR Boost
    float sdrBoostStart = 0.15f;  // SdrBoostStart (RenoFX): where the boost begins, linear (1 = SDR white), 0.001-0.99
    float sdrBoostRamp  = 1.0f;   // SdrBoostRamp (RenoFX Ramp Intensity), 0.25-4
    int   sdrBoostSpace = 0;      // SdrBoostSpace (RenoFX): 0 LMS with hue restore, 1 by brightness (Yf)
    float sdrBoostColor = 50.0f;  // SdrBoostColor (RenoFX gamut expansion of the boost), 0-100
    int   sdrBoostApl = 1;        // SdrBoostAplLimiter (RenoFX APL Limiter): less boost in bright scenes (average above 30%)
    float sdrGamut = 0.0f;    // SdrGamutExpansion: 0..1, bright saturated colours toward wider-gamut colours (0 = off)
};

static std::mutex g_cfgLock;            // guards g_shared and g_status
static Settings   g_shared;
// 1.0.58 automatic edge dilation: the most a frame was moved by the game's motion in the last second (|warp|, in a
// rendered frame's motion; frame warp's ahead, or interpolation's step back), for the game-motion pass at the game's present
static std::atomic<float> g_dilAhead{0.0f};
// LCD saver in Gradual mode (see the DX add-on): even cycles, plain strobe only.
static bool GradualSaverOn(const Settings &s)
{
    return s.lcdSwap && s.lcdGradual && s.enabled && (s.frames % 2) == 0 && !s.sine && !s.invert && !s.rolling;
}

static int   KvInt(const std::map<std::string, std::string> &kv, const char *k, int def)
{
    std::string kl = k;
    for (char &c : kl) c = (char)tolower((unsigned char)c);
    auto it = kv.find(kl);
    return it == kv.end() || it->second.empty() ? def : atoi(it->second.c_str());
}
static float KvFloat(const std::map<std::string, std::string> &kv, const char *k, float def)
{
    std::string kl = k;
    for (char &c : kl) c = (char)tolower((unsigned char)c);
    auto it = kv.find(kl);
    return it == kv.end() || it->second.empty() ? def : (float)atof(it->second.c_str());
}
template <class T> static T Clamp(T v, T lo, T hi) { return v < lo ? lo : v > hi ? hi : v; }

// Refreshes per game frame for a cap setting: Refresh 1, Half 2, Quarter 4,
// per strobe cycle = Frames, custom = CapDivisor.
static int CapPeriod(int cap, int frames, int divisor)
{
    return cap == 1 ? 1 : cap == 2 ? 2 : cap == 3 ? 4 : cap == 4 ? frames : cap == 5 ? divisor : 0;
}

static void LoadSettings(Settings &s, const std::map<std::string, std::string> &kv)
{
    s.enabled  = KvInt(kv, "Enabled", 1);
    s.method   = KvInt(kv, "Method", 1) ? 1 : 0;
    s.frames   = Clamp(KvInt(kv, "Frames", 2), 2, 8);
    s.gain     = Clamp(KvFloat(kv, "Gain", 0.8f), 0.1f, 1.0f);
    s.dfloor   = Clamp(KvFloat(kv, "DarkFloor", 0.0f), 0.0f, 1.0f);
    s.sine     = KvInt(kv, "SineBFI", 0);
    s.invert   = KvInt(kv, "InvertCycle", 0);
    s.rolloff  = KvInt(kv, "HighlightRolloff", 1);
    s.rolling  = KvInt(kv, "RollingScan", 0) ? 1 : 0;
    s.split    = KvInt(kv, "SplitCompare", 0) ? 1 : 0;
    s.splitSide = KvInt(kv, "SplitCompareSide", 0) ? 1 : 0;
    s.splitPos = std::max(5, std::min(95, KvInt(kv, "SplitComparePosition", 50)));
    s.splitSeam = std::max(0, std::min(400, KvInt(kv, "SplitCompareSeamPx", 0)));
    s.autoReload = KvInt(kv, "AutoReloadIni", 1) ? 1 : 0;
    s.osd = KvInt(kv, "Osd", 0) ? 1 : 0;
    s.frameWarp = KvInt(kv, "FrameWarp", 0) != 0 ? 1 : 0;
    s.warpMax = Clamp(KvFloat(kv, "FrameWarpMaxAhead", 1.0f), 0.25f, 1.5f);
    s.warpMinRate = Clamp(KvInt(kv, "FrameWarpMinRate", 75), 30, 95);
    s.warpGame = KvInt(kv, "FrameWarpGameMotion", 1) ? 1 : 0;
    s.warpGameFg = KvInt(kv, "FrameWarpGameMotionWithFG", 0) ? 1 : 0;
    s.warpMaxGameFg = Clamp(KvFloat(kv, "FrameWarpGameMotionMaxAheadFG", 0.10f), 0.1f, 1.5f);
    s.warpSnapX = Clamp(KvFloat(kv, "FrameWarpSnapX", 0.0f), 0.0f, 16.0f);
    s.warpSnapY = Clamp(KvFloat(kv, "FrameWarpSnapY", 0.0f), 0.0f, 16.0f);
    s.warpEven = KvInt(kv, "FrameWarpEvenPacing", 0) ? 1 : 0;
    s.warpEdge = Clamp(KvInt(kv, "FrameWarpEdge", 0), 0, 2);
    s.warpMatch = KvInt(kv, "FrameWarpPictureMatch", 1) ? 1 : 0;
    s.warpInterp = Clamp(KvInt(kv, "FrameWarpInterpolate", 0), 0, 3);
    s.warpInterpTime = KvInt(kv, "FrameWarpInterpolateByTime", 1) ? 1 : 0;
    s.crtHandoff = KvInt(kv, "CrtStandaloneHandoff", 0) ? 1 : 0;
    s.warpInterpSplat = KvInt(kv, "FrameWarpInterpolateSplat", 0) ? 1 : 0;
    s.warpInterpBoth = KvInt(kv, "FrameWarpInterpolateBoth", 1) ? 1 : 0;
    s.warpHalf = KvInt(kv, "FrameWarpHalfway", 0) ? 1 : 0;
    s.warpInterpDebug = KvInt(kv, "FrameWarpInterpolateDebug", 0) ? 1 : 0;
    s.hudCapture = KvInt(kv, "HudCapture", 0) ? 1 : 0;
    s.hudCapTargets = KvInt(kv, "HudCaptureTargets", 1) ? 1 : 0;
    s.warpGameScale = Clamp(KvFloat(kv, "FrameWarpGameMotionScale", 1.0f), 0.25f, 2.0f);
    s.warpLayerDebug = KvInt(kv, "FrameWarpHudLayerDebug", 0) ? 1 : 0;
    s.warpFgLag = Clamp(KvInt(kv, "FrameWarpGameMotionFGLag", 1), -1, 1);
    s.warpEase = KvInt(kv, "FrameWarpGameMotionEase", 1) ? 1 : 0;
    s.warpEaseNoFg = KvInt(kv, "FrameWarpGameMotionEaseNoFG", 1) ? 1 : 0;
    s.warpInputEase = KvInt(kv, "FrameWarpInputEase", 0) ? 1 : 0;
    s.warpInputEaseMs = Clamp(KvFloat(kv, "FrameWarpInputEaseMs", 60.0f), 20.0f, 300.0f);
    s.warpWholePx = KvInt(kv, "FrameWarpWholePixels", 0) ? 1 : 0;
    s.warpVecDebug = KvInt(kv, "FrameWarpVectorsDebug", 0) ? 1 : 0;
    s.warpMeasFix = KvInt(kv, "FrameWarpMeasuredWhereWrong", 0) ? 1 : 0;
    s.warpZoom = std::max(0.0f, std::min(8.0f, KvFloat(kv, "FrameWarpZoom", 0.0f)));
    s.warpEaseStr = std::max(0.0f, std::min(3.0f, KvFloat(kv, "FrameWarpGameMotionEaseStrength", 1.0f)));
    s.warpDilate = std::round(std::max(0.0f, std::min(kDilMax, KvFloat(kv, "FrameWarpGameDilate", 1.0f))) * 2.0f) * 0.5f;
    s.warpDilAuto = KvInt(kv, "FrameWarpGameDilateAuto", 0) ? 1 : 0;
    s.warpTune = std::max(0, std::min(2, KvInt(kv, "FrameWarpSelfTune", 0)));
    s.warpScaleChk = KvInt(kv, "FrameWarpGameMotionScaleCheck", 0) ? 1 : 0;
    s.warpContact = KvInt(kv, "FrameWarpContactEdges", 1) ? 1 : 0;
    s.warpShade = KvInt(kv, "FrameWarpKeepShadows", 0) ? 1 : 0;
    s.warpTuneLean = std::round(std::max(0.0f, std::min(2.0f, KvFloat(kv, "FrameWarpSelfTuneLean", 0.5f))) * 2.0f) * 0.5f;
    s.warpStillPre = KvInt(kv, "FrameWarpStillBeforeEffects", 1) ? 1 : 0;
    s.warpGuard = KvInt(kv, "FrameWarpGuard", 1) ? 1 : 0;
    s.warpPauseLb = KvInt(kv, "FrameWarpPauseCutscenes", 1) ? 1 : 0;
    s.dlssHooks = KvInt(kv, "DlssHooks", 1) ? 1 : 0;
    s.dlssLayout = KvInt(kv, "DlssInputLayout", 1);
    s.osdCorner = std::max(0, std::min(3, KvInt(kv, "OsdCorner", 1)));
    s.osdGraph = KvInt(kv, "OsdGraph", 1) ? 1 : 0;
    s.osdLoads = KvInt(kv, "OsdLoads", 1) ? 1 : 0;
    s.osdScale = std::max(0.75f, std::min(2.5f, KvFloat(kv, "OsdScale", 1.0f)));
    s.lcdSwap  = KvInt(kv, "LcdPhaseSwap", 0) ? 1 : 0;
    s.lcdSwapSec = Clamp(KvInt(kv, "LcdPhaseSwapSeconds", 5), 1, 300);
    s.lcdGradual = KvInt(kv, "LcdSaverGradual", 0) ? 1 : 0;
    s.lcdGradSec = Clamp(KvInt(kv, "LcdGradualSeconds", 1000), 20, 1200);
    s.lcdHoldSec = Clamp(KvInt(kv, "LcdGradualHoldSeconds", 120), 0, 600);
    s.lcdDriftSec = Clamp(KvInt(kv, "LcdGradualDriftSeconds", 10), 2, 60);
    s.rollSeam = Clamp(KvFloat(kv, "RollingSeam", 0.0f), 0.0f, 0.5f);
    s.rollDecay = Clamp(KvFloat(kv, "RollingPhosphorDecay", 0.2f), 0.0f, 1.0f);
    s.knee     = KvFloat(kv, "RolloffKnee", 0.75f);
    s.peakNits = Clamp(KvFloat(kv, "DisplayPeakNits", 1400.0f), 50.0f, 10000.0f);
    s.gameCap  = KvInt(kv, "CapGameToRefresh", 1);
    if (s.gameCap < 0 || s.gameCap > 6) s.gameCap = 1;
    s.capFps = Clamp(KvFloat(kv, "CapFps", 45.0f), 20.0f, 240.0f);
    s.capFpsAuto = KvInt(kv, "CapFpsAuto", 0) ? 1 : 0;
    s.capDivisor = Clamp(KvInt(kv, "CapDivisor", 3), 1, 8);
    s.pacingMode = KvInt(kv, "FramePacing", 1) ? 1 : 0;
    s.capJit = KvInt(kv, "CapJustInTime", 1) ? 1 : 0;
    s.autoCap = KvInt(kv, "AutoFrameCap", 1) ? 1 : 0;
    s.fgDllCheck = KvInt(kv, "FrameGenDllCheck", 1) ? 1 : 0;
    s.sleepGrid = KvInt(kv, "SleepLimitGrid", 1) ? 1 : 0;
    s.reflexOwn = KvInt(kv, "ReflexOwnLimit", 0) ? 1 : 0;
    s.fgReflexFix = Clamp(KvInt(kv, "FrameGenReflexFix", 1), 0, 2);
    s.alignCoarse = KvInt(kv, "ReflexAlignCoarse", 1) ? 1 : 0;
    s.reflexAtSleep = KvInt(kv, "ReflexLimitAtSleep", 1) ? 1 : 0;
    s.reflexAlign = KvInt(kv, "ReflexAlign", 1) ? 1 : 0;
    s.learnReflex = KvInt(kv, "LearnReflexStart", 1) ? 1 : 0;
    s.autoCapFrameStart = KvInt(kv, "AutoCapAtFrameStart", 1) ? 1 : 0;
    s.learnPerGame = KvInt(kv, "LearnPerGame", 1) ? 1 : 0;
    s.threadBoost = KvInt(kv, "PresenterThreadBoost", 1) ? 1 : 0;
    s.laterRelease = KvInt(kv, "LaterRelease", 0) ? 1 : 0;
    s.laterReleaseMs = Clamp(KvFloat(kv, "LaterReleaseMarginMs", 1.5f), 0.5f, 5.0f);
    s.maxAhead = Clamp(KvInt(kv, "MaxFramesAhead", 1), 0, 3);
    s.autoAhead = KvInt(kv, "AutoFramesAhead", 1) ? 1 : 0;
    s.smoothCatchUp = KvInt(kv, "SmoothCatchUp", 0) ? 1 : 0;
    s.presBuffers = Clamp(KvInt(kv, "PresenterBuffers", 3), 2, 4);
    s.vkExclusive = KvInt(kv, "VulkanExclusiveFullscreen", 1) ? 1 : 0;
    s.vkAutoRecover = KvInt(kv, "VulkanAutoRecover", 1) ? 1 : 0;
    s.ablGuard = KvInt(kv, "AblGuard", 1) ? 1 : 0;
    s.ablColor = KvInt(kv, "AblGuardColor", 1) ? 1 : 0;
    s.ablBudget = Clamp(KvInt(kv, "AblGuardBudgetNits", 250), 50, 1500);
    {
        auto it = kv.find("ablcurve");
        snprintf(s.ablCurve, sizeof(s.ablCurve), "%s", it == kv.end() ? "" : it->second.c_str());
    }
    s.hitchGuard = KvInt(kv, "HitchGuard", 1) ? 1 : 0;
    s.flashHints = KvInt(kv, "FlashHints", 1) ? 1 : 0;
    s.hitchGapMs = Clamp(KvInt(kv, "HitchGuardLoadingMs", 1000), 150, 5000);
    s.pacing   = KvInt(kv, "WaitForVBlank", 1);
    s.queueAhead = std::max(0, std::min(2, KvInt(kv, "QueueAhead", 0)));
    s.queueDark = KvInt(kv, "QueueDarkRefresh", 1) ? 1 : 0;
    s.log      = KvInt(kv, "Log", 0);
    s.ownQueue = KvInt(kv, "VulkanOwnQueue", 1) ? 1 : 0;
    s.queuePriority = Clamp(KvInt(kv, "PresenterQueuePriority", 2), 0, 2);
    s.sdrToHdr = Clamp(KvInt(kv, "SdrToHdr", 1), 0, 2);   // 2 = also in DXVK games
    s.sdrWhite = Clamp(KvFloat(kv, "SdrWhiteNits", 200.0f), 80.0f, 600.0f);
    s.sdrHiNits = KvFloat(kv, "SdrHighlightNits", 800.0f);
    if (s.sdrHiNits < 0.0f) s.sdrHiNits = 0.0f;
    if (s.sdrHiNits > 4000.0f) s.sdrHiNits = 4000.0f;
    s.sdrKnee = Clamp(KvFloat(kv, "SdrHighlightKnee", 0.65f), 0.3f, 0.95f);
    s.sdrGamma = Clamp(KvInt(kv, "SdrGamma", 0), 0, 2);
    s.sdrMethod = std::max(0, std::min(2, KvInt(kv, "SdrHighlightMethod", 0)));
    s.sdrBoostStart = std::max(0.001f, std::min(0.99f, KvFloat(kv, "SdrBoostStart", 0.15f)));
    s.sdrBoostRamp = std::max(0.25f, std::min(4.0f, KvFloat(kv, "SdrBoostRamp", 1.0f)));
    s.sdrBoostSpace = KvInt(kv, "SdrBoostSpace", 0) ? 1 : 0;
    s.sdrBoostColor = std::max(0.0f, std::min(100.0f, KvFloat(kv, "SdrBoostColor", 50.0f)));
    s.sdrBoostApl = KvInt(kv, "SdrBoostAplLimiter", 1) ? 1 : 0;
    s.sdrGamut = Clamp(KvFloat(kv, "SdrGamutExpansion", 0.0f), 0.0f, 1.0f);
    auto it = kv.find("output");
    std::string out = it == kv.end() ? "auto" : it->second;
    for (char &c : out) c = (char)tolower((unsigned char)c);
    s.output = out == "sdr" ? 0 : out == "scrgb" ? 1 : out == "hdr10" ? 2 : -1;
}
static IniSync::Keys SettingsKeys(const Settings &s)
{
    char b[64];
    std::vector<std::pair<std::string, std::string>> k;
    auto I = [&](const char *n, int v) { snprintf(b, sizeof(b), "%d", v); k.push_back({n, b}); };
    auto F = [&](const char *n, float v) { snprintf(b, sizeof(b), "%.3f", v); k.push_back({n, b}); };
    I("Enabled", s.enabled); I("Method", s.method); I("Frames", s.frames); F("Gain", s.gain);
    F("DarkFloor", s.dfloor); I("SineBFI", s.sine); I("InvertCycle", s.invert); I("HighlightRolloff", s.rolloff);
    I("RollingScan", s.rolling); I("SplitCompare", s.split); I("SplitCompareSide", s.splitSide); I("SplitComparePosition", s.splitPos); I("SplitCompareSeamPx", s.splitSeam); I("AutoReloadIni", s.autoReload); I("Osd", s.osd); I("FrameWarp", s.frameWarp); F("FrameWarpMaxAhead", s.warpMax); I("FrameWarpMinRate", s.warpMinRate); I("FrameWarpGameMotion", s.warpGame); I("FrameWarpGameMotionWithFG", s.warpGameFg); F("FrameWarpGameMotionMaxAheadFG", s.warpMaxGameFg); F("FrameWarpSnapX", s.warpSnapX); F("FrameWarpSnapY", s.warpSnapY); I("FrameWarpEvenPacing", s.warpEven); I("FrameWarpEdge", s.warpEdge); I("FrameWarpInterpolate", s.warpInterp); I("FrameWarpInterpolateByTime", s.warpInterpTime); I("FrameWarpInterpolateSplat", s.warpInterpSplat); I("FrameWarpInterpolateBoth", s.warpInterpBoth); I("FrameWarpHalfway", s.warpHalf); I("HudCapture", s.hudCapture); I("CrtStandaloneHandoff", s.crtHandoff); I("FrameWarpGameMotionEaseNoFG", s.warpEaseNoFg); F("FrameWarpGameMotionEaseStrength", s.warpEaseStr); I("FrameWarpInputEase", s.warpInputEase); F("FrameWarpInputEaseMs", s.warpInputEaseMs); I("FrameWarpWholePixels", s.warpWholePx); I("FrameWarpVectorsDebug", s.warpVecDebug); I("FrameWarpMeasuredWhereWrong", s.warpMeasFix); F("FrameWarpZoom", s.warpZoom); F("FrameWarpGameMotionScale", s.warpGameScale); F("FrameWarpGameDilate", s.warpDilate); I("FrameWarpGameDilateAuto", s.warpDilAuto); I("FrameWarpSelfTune", s.warpTune); F("FrameWarpSelfTuneLean", s.warpTuneLean); I("FrameWarpGameMotionScaleCheck", s.warpScaleChk); I("FrameWarpContactEdges", s.warpContact); I("FrameWarpKeepShadows", s.warpShade); I("FrameWarpStillBeforeEffects", s.warpStillPre); I("FrameWarpPauseCutscenes", s.warpPauseLb); I("OsdCorner", s.osdCorner); I("OsdGraph", s.osdGraph); I("OsdLoads", s.osdLoads); F("OsdScale", s.osdScale); I("LcdPhaseSwap", s.lcdSwap); I("LcdPhaseSwapSeconds", s.lcdSwapSec); I("LcdSaverGradual", s.lcdGradual); I("LcdGradualSeconds", s.lcdGradSec); I("LcdGradualHoldSeconds", s.lcdHoldSec); I("LcdGradualDriftSeconds", s.lcdDriftSec); F("RollingSeam", s.rollSeam); F("RollingPhosphorDecay", s.rollDecay);
    I("CapJustInTime", s.capJit); I("AutoFrameCap", s.autoCap); I("FrameGenDllCheck", s.fgDllCheck); I("SleepLimitGrid", s.sleepGrid); I("ReflexOwnLimit", s.reflexOwn); I("FrameGenReflexFix", s.fgReflexFix); I("ReflexLimitAtSleep", s.reflexAtSleep); I("ReflexAlign", s.reflexAlign); I("LearnReflexStart", s.learnReflex); I("ReflexAlignCoarse", s.alignCoarse); I("AutoCapAtFrameStart", s.autoCapFrameStart); I("LearnPerGame", s.learnPerGame); I("PresenterThreadBoost", s.threadBoost); I("LaterRelease", s.laterRelease); F("LaterReleaseMarginMs", s.laterReleaseMs);
    F("RolloffKnee", s.knee); F("DisplayPeakNits", s.peakNits);
    k.push_back({"Output", s.output == 0 ? "sdr" : s.output == 1 ? "scrgb" : s.output == 2 ? "hdr10" : "auto"});
    I("CapGameToRefresh", s.gameCap); I("CapDivisor", s.capDivisor); F("CapFps", s.capFps); I("CapFpsAuto", s.capFpsAuto); I("FramePacing", s.pacingMode); I("MaxFramesAhead", s.maxAhead);
    I("AutoFramesAhead", s.autoAhead); I("SmoothCatchUp", s.smoothCatchUp); I("PresenterBuffers", s.presBuffers); I("VulkanExclusiveFullscreen", s.vkExclusive); I("VulkanAutoRecover", s.vkAutoRecover); I("AblGuard", s.ablGuard); I("AblGuardColor", s.ablColor);
    I("AblGuardBudgetNits", s.ablBudget); k.push_back({"AblCurve", s.ablCurve}); I("HitchGuard", s.hitchGuard); I("HitchGuardLoadingMs", s.hitchGapMs); I("FlashHints", s.flashHints);
    I("WaitForVBlank", s.pacing); I("QueueAhead", s.queueAhead); I("QueueDarkRefresh", s.queueDark); I("Log", s.log); I("VulkanOwnQueue", s.ownQueue); I("PresenterQueuePriority", s.queuePriority);
    I("SdrToHdr", s.sdrToHdr); F("SdrWhiteNits", s.sdrWhite); F("SdrHighlightNits", s.sdrHiNits);
    F("SdrHighlightKnee", s.sdrKnee); I("SdrGamma", s.sdrGamma); I("SdrHighlightMethod", s.sdrMethod); F("SdrBoostStart", s.sdrBoostStart); F("SdrBoostRamp", s.sdrBoostRamp); I("SdrBoostSpace", s.sdrBoostSpace); F("SdrBoostColor", s.sdrBoostColor); I("SdrBoostAplLimiter", s.sdrBoostApl); F("SdrGamutExpansion", s.sdrGamut);
    return k;
}
static std::mutex g_iniMx;                    // guards g_iniBase and every read or write of the settings in the ini
static IniSync::Keys g_iniBase;               // the settings as the file held them when last read or written
static std::atomic<uint32_t> g_cfgGen{0};     // counts the settings taken from the file (the settings window checks it)
static std::atomic<bool> g_iniAgain{false};
// Everything as the file has it (at the start, Reload ini, Ctrl+Shift+R).
static void LoadShared()
{
    std::lock_guard<std::mutex> li(g_iniMx);
    Settings s;
    LoadSettings(s, ReadIni());
    g_iniBase = SettingsKeys(s);
    std::lock_guard<std::mutex> l(g_cfgLock);
    g_shared = s;
    g_cfgGen++;
}
static bool KvHas(const std::map<std::string, std::string> &kv, const char *k)
{
    std::string kl = k;
    for (char &c : kl) c = (char)tolower((unsigned char)c);
    return kv.count(kl) != 0;
}
// BFIPresenter.ini edited while the game runs: only what changed in the file is taken; what was changed in the settings
// window and not saved stays (1.0.77: the whole file was read, also after a button here had saved a single setting).
static void MergeIni()
{
    std::lock_guard<std::mutex> li(g_iniMx);
    auto kv = ReadIni();
    if (kv.empty()) return;
    Settings f, cur;
    LoadSettings(f, kv);
    uint32_t gen;
    { std::lock_guard<std::mutex> l(g_cfgLock); cur = g_shared; gen = g_cfgGen.load(); }
    IniSync::Keys use, base = g_iniBase;
    const std::string names = IniSync::Merge(base, SettingsKeys(cur), SettingsKeys(f), [&](const char *k) { return KvHas(kv, k); }, use);
    for (auto &e : use)
    {
        std::string kl = e.first;
        for (char &c : kl) c = (char)tolower((unsigned char)c);
        kv[kl] = e.second;
    }
    Settings s;
    LoadSettings(s, kv);                                   // the ini-only settings come from the file either way
    if (memcmp(&s, &cur, sizeof(Settings)) != 0)
    {
        {
            std::lock_guard<std::mutex> l(g_cfgLock);
            if (gen != g_cfgGen.load() || memcmp(&g_shared, &cur, sizeof(Settings)) != 0) { g_iniAgain = true; return; }
            g_shared = s;
            g_cfgGen++;
        }
        LOGI("BFI Presenter: BFIPresenter.ini changed -- read again%s%s", names.empty() ? "" : ": ", names.c_str());
    }
    g_iniBase = base;
}
static void SaveSettings(const Settings &s)
{
    std::lock_guard<std::mutex> li(g_iniMx);
    const auto kv = ReadIni();
    const IniSync::Keys w = IniSync::ToSave(g_iniBase, SettingsKeys(s), [&](const char *k) { return KvHas(kv, k); });
    if (!w.empty() && !WriteIni(w, false)) { LOGW("BFI Presenter: BFIPresenter.ini couldn't be written"); return; }
    std::string names;
    for (auto &k : w)
    {
        IniSync::Set(g_iniBase, k.first, k.second);
        if (w.size() <= 20) names += (names.empty() ? ": " : ", ") + k.first + "=" + k.second;
    }
    LOGI("BFI Presenter: settings saved (%d changed)%s", (int)w.size(), names.c_str());
}
// One key, from a button in the settings window that saves it at once.
static void SaveKey(const char *k, const char *v)
{
    std::lock_guard<std::mutex> li(g_iniMx);
    if (WriteIni({ { k, v } }, false)) IniSync::Set(g_iniBase, k, v);
}

// ---------------------------------------------------------------- status (overlay)
struct Status
{
    int    fseState = -1;                   // exclusive fullscreen: -1 not used, 0 not held, 1 held
    int    managed = 0;
    char   reason[256] = "Waiting for the game's swap chain.";
    int    running = 0;
    int    outType = -1;
    uint32_t width = 0, height = 0, images = 0, realImages = 0;
    int    format = 0, colorSpace = 0;
    double refreshHz = 0.0, gameFps = 0.0, frameAgeMs = 0.0;
    int    driftOn = 0;                     // the game runs on a clock of its own, a little off the display (common/bfi_clockdrift.h)
    double driftFps = 0.0, driftHz = 0.0, driftSuggest = 0.0, driftSlip = 0.0;
    int    late = 0, frameRepeats = 0, frameSkips = 0, slotWaits = 0, reused = 0;
    int    ipBetween = 0;               // per second: strobe cycles drawn between two frames (as DX, 1.0.53)
    int    picRepeats = 0;              // per second: the same picture lit again (as DX, 1.0.53)
    int    unevenRep = 0, unevenSkip = 0;   // per second: strobe cycles short of / ahead of the expected step
    int    warpOn = 0;                      // frame warp: 0 off, 1 waiting (frame rate outside its range), 2 at work, -1 unavailable
    int    ipNow = 0;                       // frame interpolation (as DX): 0 off or not behind, 1 only the missing frames, 2 even pacing,
                                            // -1 not with frame generation, -2 needs the game's motion
    int    ipCan = 0;                       // 1: frame interpolation can run now (as DX: what it needs is prepared even while
                                            // frame warp itself waits)
    int    warpCycles = 0;                  // per second: strobe cycles shown moved ahead
    double warpAvg = 0.0, warpRate = 0.0;   // their average offset (game frames); the game's frames per strobe cycle
    int    warpSrc = 0;                     // what moved them: 0 the measured motion, 1 the game's vectors and depth, 2 its vectors only
    int    warpGameState = 0;               // the game's motion: 0 no DLSS call seen, 1 vectors and depth, 2 vectors only
    int    lrState = 0;                     // just-in-time release: 0 off, 1 measuring, 2 active, 3 at its limit
    double lrEst = 0.0, lrMargin = 0.0;
    int    lrMisses = 0;
    int    qaPrimes = 0, qaSkips = 0;           // queue ahead: extra refreshes queued / ticks skipped (per second)
    bool   hitchPaused = false;
    int    flashHint = 0;          // missed refreshes keep coming back (3 of the last 10 s; off after 30 s without)
    // 1.0.57 (as DX): GPU load (Windows' counters, -1 unknown), the presenter's waits behind GPU work over a refresh (last
    // 10 s) and the longest (ms), Queue one refresh ahead automatic on
    double gpuLoad = -1.0, gpuGame = -1.0;
    int    gpuStalls = 0;
    double gpuWaitMax = 0.0;
    int    qaAuto = 0;
    bool   limitSuspect = false;   // something caps the presenter below the display refresh
    bool   vramOver = false;       // the game uses more video memory than its budget (DXGI)
    double vramUse = 0.0, vramBudget = 0.0;   // MB
    int    aheadInUse = 1;
    int    autoCapDown = 0;                 // automatic frame cap: one game frame per strobe cycle in use
    int    autoCapProbe = 0;                // automatic frame cap: trying the Refresh rate again
    int    fsState = 0;                     // frame start timing: 0 off, 1 checking, 2 searching, 3 in use, 4 not needed
    double fsLeadMs = 0.0;                  // frame start timing: release this long before the lit refresh
    float  autoFps = 0.0f;                  // the automatic frame rate cap's rate now (0: not in use)
    int    fgActive = 0;                    // a frame-generation DLL is loaded (the automatic cap stays at Refresh)
    int    rfxLimitUs = 0;                  // Reflex frame limit at the game's sleep (frame generation), per rendered frame
    double rawAvg = -1.0, litAvg = -1.0, ceilInUse = 0.0;
    double aplNow = -1.0, aplCut = 0.0;   // RenoFX APL Limiter: scene average (0..1 of SDR white; -1 = off) and boost removed
    int    sharedQueue = 0;
    char   queueInfo[160] = "";     // presenter GPU queue in use (overlay)
    int    layerOrder = 0;      // 0 unknown, 1 below ReShade (good), 2 ReShade not above the layer
    char   caller[64] = "";
};
static Status g_status;
static void SetReason(int managed, const char *fmt, ...)
{
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    std::lock_guard<std::mutex> l(g_cfgLock);
    g_status.managed = managed;
    snprintf(g_status.reason, sizeof(g_status.reason), "%s", b);
}

// ---------------------------------------------------------------- dispatch
template <class T> static void *Key(T h) { return *(void **)h; }

#define BFI_INSTANCE_FUNCS(X) \
    X(DestroyInstance) X(EnumerateDeviceExtensionProperties) X(GetPhysicalDeviceQueueFamilyProperties) \
    X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceProperties) X(GetPhysicalDeviceSurfaceSupportKHR) \
    X(GetPhysicalDeviceSurfaceCapabilitiesKHR) X(GetPhysicalDeviceFormatProperties) X(DestroySurfaceKHR) \
    X(GetPhysicalDeviceSurfaceFormatsKHR)

struct InstanceData
{
    VkInstance instance = VK_NULL_HANDLE;
    PFN_vkGetInstanceProcAddr gipa = nullptr;
#define X(n) PFN_vk##n n = nullptr;
    BFI_INSTANCE_FUNCS(X)
#undef X
#ifdef _WIN32
    PFN_vkCreateWin32SurfaceKHR CreateWin32SurfaceKHR = nullptr;
#endif
};

#define BFI_DEVICE_FUNCS(X) \
    X(DestroyDevice) X(GetDeviceQueue) X(DeviceWaitIdle) X(QueueWaitIdle) X(QueueSubmit) \
    X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR) X(AcquireNextImageKHR) X(QueuePresentKHR) \
    X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(BindImageMemory) X(AllocateMemory) X(FreeMemory) \
    X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory) X(MapMemory) X(UnmapMemory) \
    X(CreateImageView) X(DestroyImageView) X(CreateSampler) X(DestroySampler) \
    X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreateDescriptorPool) X(DestroyDescriptorPool) \
    X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(CreatePipelineLayout) X(DestroyPipelineLayout) \
    X(CreateShaderModule) X(DestroyShaderModule) X(CreateGraphicsPipelines) X(DestroyPipeline) \
    X(CreateRenderPass) X(DestroyRenderPass) X(CreateFramebuffer) X(DestroyFramebuffer) \
    X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer) \
    X(ResetCommandBuffer) X(CmdPipelineBarrier) X(CmdCopyImage) X(CmdBeginRenderPass) X(CmdEndRenderPass) \
    X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdPushConstants) X(CmdSetViewport) X(CmdSetScissor) X(CmdDraw) \
    X(CmdCopyImageToBuffer) X(CreateFence) X(DestroyFence) X(WaitForFences) X(ResetFences) X(GetFenceStatus) \
    X(CreateSemaphore) X(DestroySemaphore)

// Optional entry points (may be absent: extension or version not enabled).
#define BFI_DEVICE_OPT_FUNCS(X) \
    X(QueueSubmit2) X(QueueSubmit2KHR) X(QueueBindSparse) X(AcquireNextImage2KHR) X(WaitForPresentKHR) \
    X(GetSwapchainStatusKHR) X(ReleaseSwapchainImagesEXT) X(GetDeviceQueue2) \
    X(AcquireFullScreenExclusiveModeEXT) X(ReleaseFullScreenExclusiveModeEXT) \
    X(SetLatencySleepModeNV) X(LatencySleepNV) X(CreateComputePipelines) X(CmdDispatch) \
 X(CreateQueryPool) X(DestroyQueryPool) X(CmdResetQueryPool) X(CmdWriteTimestamp) X(GetQueryPoolResults) \
    X(CmdBeginRenderPass2) X(CmdBeginRenderPass2KHR) X(CmdBeginRendering) X(CmdBeginRenderingKHR) X(CmdDrawIndexed) \
    X(CmdDrawIndirect) X(CmdDrawIndexedIndirect) X(CmdCopyImage2) X(CmdCopyImage2KHR) X(CmdBlitImage) X(CmdBlitImage2) \
    X(CmdBlitImage2KHR) X(CmdClearColorImage) \
    X(CmdEndRenderPass2) X(CmdEndRenderPass2KHR) X(CmdEndRendering) X(CmdEndRenderingKHR) X(CreateRenderPass2) X(CreateRenderPass2KHR)

struct Swapchain;
struct DeviceData
{
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice phys = VK_NULL_HANDLE;
    InstanceData *inst = nullptr;
    bool fse = false;              // VK_EXT_full_screen_exclusive enabled (VulkanExclusiveFullscreen=1)
    PFN_vkGetDeviceProcAddr gdpa = nullptr;
    PFN_vkSetDeviceLoaderData setLoaderData = nullptr;
#define X(n) PFN_vk##n n = nullptr;
    BFI_DEVICE_FUNCS(X)
    BFI_DEVICE_OPT_FUNCS(X)
#undef X
    bool     ok = false;               // all required functions found
    uint32_t family = UINT32_MAX;      // queue family of the presenter queue
    VkQueue  queue = VK_NULL_HANDLE;   // presenter queue
    bool     sharedQueue = false;      // presenter queue is one of the game's (locked in every queue call)
    std::vector<uint32_t> families;    // every family the device created queues in
    VkPhysicalDeviceMemoryProperties mem = {};
    std::recursive_mutex qlock;        // external synchronisation of 'queue'
    // Realtime queue (PresenterQueuePriority): a compute queue in a family the game doesn't use, created at a raised
    // global priority. Vulkan sets the priority per family entry, so it can't be the graphics family's: that would
    // raise the game's queues with it. The presenter's BFI pass runs there as a compute shader.
    uint32_t rtFamily = UINT32_MAX;
    VkQueue  rtQueue = VK_NULL_HANDLE;
    int      rtPrio = 0;               // VK_QUEUE_GLOBAL_PRIORITY_*: 1024 realtime, 512 high, 0 none
    std::mutex rtLock;                 // the presenter thread and teardown
};

static std::mutex g_mapLock;
static std::unordered_map<void *, InstanceData *> g_instances;   // instance / physical device key
static std::unordered_map<void *, DeviceData *>   g_devices;     // device / queue / command buffer key
static std::unordered_map<uint64_t, void *>       g_surfaceWindow; // VkSurfaceKHR -> HWND

static InstanceData *GetInst(void *key)
{
    std::lock_guard<std::mutex> l(g_mapLock);
    auto it = g_instances.find(key);
    return it == g_instances.end() ? nullptr : it->second;
}
static DeviceData *GetDev(void *key)
{
    std::lock_guard<std::mutex> l(g_mapLock);
    auto it = g_devices.find(key);
    return it == g_devices.end() ? nullptr : it->second;
}

static std::atomic<long> g_vkSleepSec{0};       // the game's Reflex sleep calls this second (rendered frames)
static std::atomic<double> g_vkSleepLastT{0.0};  // last Reflex sleep call
static std::atomic<int>  g_vkSleepLimitUs{0};    // Reflex frame limit applied in the game's sleep call, per rendered frame (0 = off)
static std::atomic<int>  g_vkFgFactor{1};        // presents per rendered frame, from Reflex sleep calls
static std::atomic<int>  g_vkOwnLimit{0};        // ReflexOwnLimit (copied from the settings)
static std::atomic<int>  g_vkSleepGrid{1};       // SleepLimitGrid (copied from the settings)
static std::atomic<bool> g_vkAlignHunted{false};  // the Reflex limit's alignment went round the strobe cycle: off for the session
static std::atomic<int>  g_vkSleepPhaseUs{-1};   // where in the strobe cycle the sleep limit starts frames now (-1: not on the grid)
static std::atomic<double> g_vkSleepPhaseT{0.0};
static std::atomic<int>  g_vkSleepShiftUs{0};    // move the sleep limit's next wake-up by this much (+ later), taken once
static std::atomic<bool> g_vkRfxBad{false};
// vp3: the hitch guard's pauses (the last 8), for the limit at the game's Reflex sleep to back off and for "gave up" to be
// remembered only from a steady session.
static std::atomic<double> g_vkPauseT[8];
static std::atomic<int> g_vkPauseN{0};
static std::atomic<bool> g_vkAtSleepBad{false};   // the limit at the game's Reflex sleep led to missed refreshes: off for the session
// The pauses while the limit at the game's Reflex sleep was on without frame generation (from 2 s after it came on), kept
// across swap chain rebuilds (vp4: the third pause came 0.6 s before an automatic rebuild, which switched the limit off
// and on again and started the count over).
static std::atomic<double> g_vkAtSleepPauseT[8];
static std::atomic<int> g_vkAtSleepPauseN{0};
static std::atomic<double> g_vkAtSleepOnT{0.0};
static int VkAtSleepPausesSince(double since)
{
    int n = 0;
    const int k = g_vkAtSleepPauseN.load();
    for (int i = 0; i < 8 && i < k; i++) if (g_vkAtSleepPauseT[i].load() >= since) n++;
    return n;
}
static std::atomic<bool> g_vkHuntSteady{true};    // presentation was steady when the alignment went round the strobe cycle
static int VkPausesSince(double since)
{
    int n = 0;
    const int k = g_vkPauseN.load();
    for (int i = 0; i < 8 && i < k; i++) if (g_vkPauseT[i].load() >= since) n++;
    return n;
}      // the game collapsed under the limit: off for the session
static bool g_active = false;      // BFIPresenter.ini found: the layer manages swap chains in this process
static std::atomic<bool> g_surfCaps2Ext{false};    // VK_KHR_get_surface_capabilities2 enabled (needed by full_screen_exclusive)
static std::atomic<bool> g_colorspaceExt{false};   // VK_EXT_swapchain_colorspace enabled (HDR10 presentation possible)
static int  g_dumpFrames = 0;      // diagnostics: write the first N presented refreshes as PPM files (8-bit formats)

// ---------------------------------------------------------------- swap chain state
static const uint32_t kMaxImg = 8;
static const uint32_t kStage  = 7;       // ring of finished game frames (seven since frame warp: it keeps the frame shown before)

struct Constants
{
    uint32_t outType, slot, frames, method;
    float    gain, dfloor, knee, ceilLin;
    uint32_t flags;
    float    sdrScale;    // SDR in, HDR10 out: SDR white in 80-nit units
    float    sdrKnee;     // highlight expansion knee (linear, 1 = SDR white)
    float    sdrPeak;     // expanded SDR white (80-nit units); <= sdrScale = off
    float    seam;        // rolling scan: blended zone between bands (fraction of the height)
    float    decay;       // rolling scan: phosphor decay time in sub-frames (0 = hard bands)
    float    soften;      // 0..1: blend toward the steady average picture (LCD phase swap fade)
    float    phase;       // LCD gradual saver: start of the lit window within the first sub-frame, 0..1
    uint32_t store;       // compute path: 1 swap R and B (B-first swap chain format), 2 sRGB-encode (_SRGB swap chain format)
    float    gamut;       // SDR shown as HDR10: gamut expansion strength (0 = off)
    float    splitX, splitSeam;   // split comparison: seam position and soft width, output pixels
    uint32_t splitMode;           // 0 off, 1 left side without BFI, 2 right side
    float    rfxRamp, rfxColor;         // SDR to HDR with RenoFX's HDR Boost: Ramp Intensity, colour blend 0..1
    float    rfxApl;                    // its APL Limiter: 1 = on (GPU-measured from the frame being shown)
    float    warp;                      // frame warp: share of the measured motion the frame is moved ahead (0 = off);
                                        // with the game's own motion (warpSrc != 0): game frames ahead
    uint32_t warpSrc;                   // 0 motion from the picture, 1 the game's motion vectors and depth, 2 its vectors only
    float    warpPrevN;                 // the game's own motion: game frames back to the frame shown before
    float    warpSnapX, warpSnapY;      // moves rounded to whole steps of this many game-frame pixels (0 = off)
    float    warpLag;                   // the game's motion with frame generation: shown frames behind its vectors' frame
    uint32_t osdA, osdB;                // frame warp: the BFI OSD on the frame, left | top << 16 and right | bottom << 16
                                        // (game-frame pixels; 0 = none): never moved (1.0.47)
};
static_assert(sizeof(Constants) <= 128, "push constants: 128 bytes is the most every GPU offers");

// ABL guard: the screen average of the brightest refresh in the cycle when
// every 32x18 cell's lit value is capped at C. Plain strobe: the lit refresh.
// Rolling scan: refresh j lights band j only (plus, with Variable MPRT, what
// the other bands spill above C into their dark refreshes), so each refresh
// carries roughly 1/frames of the light. NOT used: on the A95L the panel's
// own ABL still dimmed bright areas with rolling scan on, so its limiter does
// not go by each refresh's average -- the guard keeps measuring as if the
// whole screen were lit, rolling or not.
// ABL guard window curve (#71): the brightness the panel sustains for a white area of a given size. An OLED's
// limit depends on how much of the screen is bright, not only on the average: a panel holding 250 nits full-screen
// may hold 600 on 25% of it and 1400 on 10%, so a 25% area at 800 nits trips its limiter at an average of only
// 200. Each cell counts as its brightness against the largest area the panel holds at that brightness (a 600-nit
// cell counts 4 on that curve), and the lit refresh may average at most 1. Without AblCurve the curve runs from
// DisplayPeakNits at 10% to AblGuardBudgetNits full-screen.
struct AblCurveT { int n = 0; double a[8] = {}, L[8] = {}; };   // area fraction (ascending), nits (non-increasing)

static AblCurveT AblMakeCurve(const char *spec, double peak, double budget)
{
    AblCurveT c;
    for (const char *p = spec; p && *p && c.n < 8;)
    {
        double ar = 0.0, nt = 0.0;
        if (sscanf(p, " %lf : %lf", &ar, &nt) == 2 && ar > 0.0 && ar <= 100.0 && nt >= 50.0 && nt <= 10000.0)
        {
            c.a[c.n] = ar / 100.0;
            c.L[c.n] = nt;
            c.n++;
        }
        const char *q = strchr(p, ',');
        if (!q) break;
        p = q + 1;
    }
    if (c.n == 0)
    {
        c.a[0] = 1.0; c.L[0] = budget; c.n = 1;
        if (peak > budget) { c.a[0] = 0.10; c.L[0] = peak; c.a[1] = 1.0; c.L[1] = budget; c.n = 2; }
        return c;
    }
    for (int i = 1; i < c.n; i++)                       // sort by area
        for (int j = i; j > 0 && c.a[j] < c.a[j - 1]; j--)
        {
            std::swap(c.a[j], c.a[j - 1]);
            std::swap(c.L[j], c.L[j - 1]);
        }
    for (int i = 1; i < c.n; i++) c.L[i] = std::min(c.L[i], c.L[i - 1]);   // a larger area never holds more
    if (c.a[c.n - 1] < 1.0)
    {
        if (c.n < 8) c.n++;
        c.a[c.n - 1] = 1.0;
        c.L[c.n - 1] = std::min(budget, c.L[c.n - 2]);   // no full-screen point: the budget
    }
    return c;
}

// How much of the panel's budget one cell at L nits uses: L / full-screen level up to that level, then 1 / (the
// largest area the panel holds at L), interpolated in log-log between the curve's points.
static double AblWeight(const AblCurveT &c, double L)
{
    const double full = c.L[c.n - 1];
    if (L <= full || c.n < 2) return L / full;
    int i = c.n - 2;
    while (i > 0 && L > c.L[i]) i--;
    double la;
    if (c.L[i] <= c.L[i + 1] * 1.0001) la = (L <= c.L[i]) ? log(c.a[i + 1]) : log(1e-3);
    else
    {
        const double t = (log(L) - log(c.L[i])) / (log(c.L[i + 1]) - log(c.L[i]));
        la = log(c.a[i]) + t * (log(c.a[i + 1]) - log(c.a[i]));
    }
    return 1.0 / std::max(exp(la), 1e-3);
}

// Average budget use of a lit refresh with every cell capped at C (1 = at the panel's limit).
static double AblLoadAt(const float *cells, double C, const AblCurveT &curve)
{
    double a = 0.0;
    for (int i = 0; i < 32 * 18; i++) a += AblWeight(curve, std::min((double)cells[i], C));
    return a / (32.0 * 18.0);
}

static double AblAvgAt(const float *cells, double C, bool rolling, int frames, bool mprt)
{
    if (frames < 2) frames = 2;          // BFI off: a measurement taken while it was on
    if (!rolling || frames < 2)
    {
        double a = 0.0;
        for (int i = 0; i < 32 * 18; i++) a += std::min((double)cells[i], C);
        return a / (32.0 * 18.0);
    }
    double worst = 0.0;
    for (int j = 0; j < frames; j++)
    {
        double a = 0.0;
        for (int y = 0; y < 18; y++)
        {
            const int band = std::min((int)((y + 0.5) * frames / 18.0), frames - 1);
            for (int x = 0; x < 32; x++)
            {
                const double v = cells[y * 32 + x];
                if (band == j) a += std::min(v, C);
                else if (mprt)
                {
                    const double spill = std::max(v - C, 0.0);
                    a += frames == 2 ? std::min(spill, C) : spill / (frames - 1);
                }
            }
        }
        worst = std::max(worst, a);
    }
    return worst / (32.0 * 18.0);
}


static const int kLr = 64;               // just-in-time release: per-frame release records

struct CopyCmds
{
    VkCommandPool   pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd[kStage] = {};
};

struct Swapchain
{
    DeviceData    *d = nullptr;
    VkSwapchainKHR real = VK_NULL_HANDLE;   // also the handle the game sees
    VkSurfaceKHR   surface = VK_NULL_HANDLE;
    void          *hwnd = nullptr;
    VkFormat       format = VK_FORMAT_UNDEFINED;
    VkColorSpaceKHR colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkExtent2D     extent = {};
    VkImageUsageFlags realUsage = 0;
    VkFormat       realFormat = VK_FORMAT_UNDEFINED;     // differs from 'format' when SDR is presented as HDR10
    bool           hdrUpgrade = false;
    bool           rtPresent = false;      // the realtime queue presents too (else the presenter queue, after it)

    // stand-in images the game renders to
    uint32_t       nVirt = 0;
    VkImage        virt[kMaxImg] = {};
    VkDeviceMemory virtMem[kMaxImg] = {};
    VkSemaphore    virtSem[kMaxImg] = {};   // signalled when the copy out of the image is done
    bool           virtPending[kMaxImg] = {};
    uint32_t       nextVirt = 0;

    // staging ring (game frames ready to be shown)
    VkImage        stage[kStage] = {};
    VkDeviceMemory stageMem[kStage] = {};
    VkImageView    stageView[kStage] = {};
    VkFence        copyFence[kStage] = {};
    bool           copySubmitted[kStage] = {};
    bool           copyDone[kStage] = {};
    uint64_t       stageId[kStage] = {};        // game frame number (0 = empty / being rewritten)
    double         stageTime[kStage] = {};
    uint64_t       stagePresentId[kStage] = {};
    uint64_t       slotReadSub[kStage] = {};    // presenter submission that last read the slot
    // Frame warp with the game's own motion (gvk): a motion texture per staging slot at half the frame's size, written at
    // the game's present from the vectors and depth it handed DLSS for that frame.
    VkImage        gFlow[kStage] = {};
    VkDeviceMemory gFlowMem[kStage] = {};
    VkImageView    gFlowView[kStage] = {};
    uint32_t       gW = 0, gH = 0;
    bool           gFlowInit[kStage] = {};      // in GENERAL
    bool           gPend[kStage] = {};          // written for the frame being staged in the slot
    uint64_t       gSlotId[kStage] = {};        // the game frame its motion texture is for (0 = none)
    bool           gSlotDepth[kStage] = {};
    float          gSlotLag[kStage] = {};
    bool           gPendCut[kStage] = {};
    uint64_t       gCutId = 0;                  // the last frame the game flagged as a camera cut
    int            presCurSlot = -1;
    int            presCurSlot2 = -1;           // split comparison: the newer frame its side without BFI shows
    int            presPrevSlot = -1;           // frame warp: the frame shown before the current one (kept in the ring)
    std::map<uint32_t, CopyCmds> copyCmds;      // per queue family the game presents from
    std::mutex     lock;                        // stage arrays
    std::mutex     submitLock;                  // game-side presents
    uint64_t       frameId = 0;
    uint64_t       recentId[8] = {};
    int            recentSlot[8] = {};
    uint64_t       nextTick = 0;

    // FrameWarpStillBeforeEffects (1.0.48): the game's frame from before ReShade's effects -- copied at
    // reshade_begin_effects into `clean` (on ReShade's command buffer), then at the game's present with the frame into
    // its staging slot's pre[] (the presenter's still test reads it there)
    VkImage        pre[kStage] = {};
    VkDeviceMemory preMem[kStage] = {};
    VkImageView    preView[kStage] = {};
    bool           preOk[kStage] = {};          // the slot's frame has one
    VkImage        clean = VK_NULL_HANDLE;
    VkDeviceMemory cleanMem = VK_NULL_HANDLE;
    std::atomic<bool> preCapturedWin{false};    // it is from right before ReShade's window (open), with the effects (1.0.77)
    bool           preWin[kStage] = {};         // and which slots' copies are
    std::atomic<bool> preCaptured{false};       // `clean` holds this frame's (set at reshade_begin_effects, taken at present)

    // CRT hand-off (CrtStandaloneHandoff, 1.0.54 test; bfi_crt_vk.h): CRT-Standalone's halation, glow and wide glow --
    // copied at reshade_finish_effects into crtCur (on ReShade's command buffer), then at the game's present into the slot
    VkImage        crtCur[3] = {};
    VkDeviceMemory crtCurMem[3] = {};
    VkFormat       crtFmt[3] = {};
    uint32_t       crtW[3] = {}, crtH[3] = {};
    bool           crtCurHas[3] = {};           // in the shader (compiled out: none)
    bool           crtCurFailed = false;
    std::atomic<bool> crtCurOk{false};          // copied this frame
    VkImage        crtSlot[3][kStage] = {};
    VkDeviceMemory crtSlotMem[3][kStage] = {};
    VkImageView    crtSlotView[3][kStage] = {};
    std::atomic<bool> crtSlotOk[kStage] = {};   // the slot's frame has its copies
    bool           crtSlotsMade = false, crtSlotsFailed = false, crtSlotsInit = false;
    std::atomic<uint32_t> crtSlotGen{0};
    // h4: while ReShade's window is open, the finished frame before it is drawn (at reshade_finish_effects) -- where the
    // frame shown differs from it is ReShade's window, shown without the pattern (as DX's CrtOverlay). Made when first needed.
    VkImage        crtBaseCur = VK_NULL_HANDLE;
    VkDeviceMemory crtBaseCurMem = VK_NULL_HANDLE;
    bool           crtBaseCurFailed = false;
    std::atomic<bool> crtBaseCurOk{false};
    VkImage        crtBase[kStage] = {};
    VkDeviceMemory crtBaseMem[kStage] = {};
    VkImageView    crtBaseView[kStage] = {};
    std::atomic<bool> crtBaseOk[kStage] = {};
    bool           crtBaseMade = false, crtBaseFailed = false;
    std::atomic<uint32_t> crtBaseGen{0};
    // 1.0.58-t4: freed 5 s after ReShade's window closes (a game near its video memory budget went over it with them):
    // the presenter switches to sets without them (crtBaseGenAck), and a second later they go
    std::atomic<uint32_t> crtBaseGenAck{0};
    bool           crtBaseRetiring = false;
    uint32_t       crtBaseRetireGen = 0;
    double         crtBaseClosedT = 0.0, crtBaseRetireT = 0.0;

    // presenter
    uint32_t       nReal = 0;
    VkImage        realImg[kMaxImg] = {};
    std::thread    thread;
    std::atomic<bool> running{false}, failed{false}, stopReq{false};
    std::atomic<uint64_t> presDoneSub{0};
    std::atomic<uint64_t> ticks{0};
    std::mutex     tickLock;
    std::condition_variable tickCv;
    std::atomic<uint64_t> shownPresentId{0};
    std::mutex     presIdLock;
    std::condition_variable presIdCv;
    std::atomic<int>  status{VK_SUCCESS};       // VK_ERROR_OUT_OF_DATE_KHR etc. from the real swap chain
    std::atomic<bool> suboptimal{false};
    bool fse = false;                      // created for application-controlled exclusive fullscreen
    bool fseHeld = false;                  // exclusive fullscreen currently acquired
    std::thread       winThread;           // diagnostics: windows over the game
    std::atomic<bool> winRun{false};
    std::atomic<bool> winDumpReq{false};   // presentation slowed down: log the windows over the game
    std::atomic<bool> retired{false};
    std::atomic<int>  maxAhead{1};
    std::atomic<bool> autoCapDown{false};       // automatic frame cap: the game gets one frame per strobe cycle
    std::atomic<long long> capWaitUs{0};
    std::atomic<int>  capWaits{0}, slotWaits{0}, staged{0};
    std::atomic<double> lastPresentT{0.0};
    bool           firstFrameLogged = false;

    // Frame cap alignment and just-in-time release (DX12 add-on v0.69, v0.73-v0.76)
    std::atomic<int>    tickSlot{0}, strobeFrames{2};   // strobe slot of the refresh drawn at the last tick
    std::atomic<double> tickT{0.0};                     // Now() of the last tick
    std::atomic<double> period{1.0 / 120.0};
    std::atomic<bool>   lrAllowed{false};
    std::atomic<double> lrLead{0.0};                    // release this long before the target refresh (0 = as before)
    std::atomic<bool>   fsCtl{false};                   // automatic frame cap: the frame start timing is in charge (no just-in-time release)
    std::atomic<bool>   fsOn{false};                    // ... and releases the game fsLead before the lit refresh
    std::atomic<double> fsLead{0.0};
    std::atomic<long long> gapMaxUs{0};                 // longest gap between the game's frames this second (frame start timing)
    double              lastStageT = 0.0;               // when the last game frame was staged (submitLock)
    std::atomic<double> lrWindow{1.0 / 120.0};          // time between releases at the current cap
    std::atomic<float>  lrBaseMs{1.5f};
    uint64_t            jitTarget = 0;                  // tick of the lit refresh the last frame was released for
    double              lrRelT[kLr] = {}, lrDeadline[kLr] = {};
    uint64_t            lrRelId[kLr] = {};
    // Release -> flash for every frame (the timing log): when the game's present returned (it then starts its next
    // frame), and when that frame's copy finished on the GPU (how long it was ready before its lit pick).
    double              gRelT[kLr] = {}, gDoneT[kLr] = {};
    uint64_t            gRelId[kLr] = {}, gDoneId[kLr] = {};
    int                 lrSlot[kLr] = {};
    std::atomic<uint64_t> lrStaged{0};
    std::thread         lrThread;
    std::atomic<bool>   lrRun{false};
    std::mutex          lrMx;
    std::condition_variable lrCv;
};
static std::unordered_map<uint64_t, Swapchain *> g_swapchains;   // by real handle (g_mapLock)
static Swapchain *GetSC(VkSwapchainKHR h)
{
    std::lock_guard<std::mutex> l(g_mapLock);
    auto it = g_swapchains.find((uint64_t)h);
    return it == g_swapchains.end() ? nullptr : it->second;
}
static std::unordered_map<void *, uint32_t> g_queueFamily;        // VkQueue -> family (g_mapLock)
static uint32_t QueueFamilyOf(VkQueue q)
{
    std::lock_guard<std::mutex> l(g_mapLock);
    auto it = g_queueFamily.find((void *)q);
    return it == g_queueFamily.end() ? UINT32_MAX : it->second;
}

// ---------------------------------------------------------------- helpers
static uint32_t FindMemType(DeviceData *d, uint32_t bits, VkMemoryPropertyFlags want)
{
    for (uint32_t i = 0; i < d->mem.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (d->mem.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}
static bool CreateImageMem(DeviceData *d, const VkImageCreateInfo &ici, VkImage *img, VkDeviceMemory *mem)
{
    if (d->CreateImage(d->device, &ici, nullptr, img) != VK_SUCCESS) { *img = VK_NULL_HANDLE; return false; }
    VkMemoryRequirements mr;
    d->GetImageMemoryRequirements(d->device, *img, &mr);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex = FindMemType(d, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX) ai.memoryTypeIndex = FindMemType(d, mr.memoryTypeBits, 0);
    if (ai.memoryTypeIndex == UINT32_MAX || d->AllocateMemory(d->device, &ai, nullptr, mem) != VK_SUCCESS)
    { *mem = VK_NULL_HANDLE; return false; }
    return d->BindImageMemory(d->device, *img, *mem, 0) == VK_SUCCESS;
}
static VkImageMemoryBarrier ImgBarrier(VkImage img, VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst)
{
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    b.srcAccessMask = src;
    b.dstAccessMask = dst;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    return b;
}
static bool IsSrgbFormat(VkFormat f)
{
    switch (f)
    {
    case VK_FORMAT_R8G8B8A8_SRGB: case VK_FORMAT_B8G8R8A8_SRGB: case VK_FORMAT_A8B8G8R8_SRGB_PACK32:
    case VK_FORMAT_R8G8B8_SRGB: case VK_FORMAT_B8G8R8_SRGB: return true;
    default: return false;
    }
}
static int ResolveOutput(const Settings &s, const Swapchain *sc)
{
    const bool srgbFmt = IsSrgbFormat(sc->format);
    if (sc->hdrUpgrade) return srgbFmt ? 5 : 4;          // SDR game, HDR10 presentation
    if (s.output >= 0) return (s.output == 0 && srgbFmt) ? 3 : s.output;
    // A 16-bit float swap chain is scRGB whatever colour space it reports
    // (mods that upgrade SDR games to HDR leave it at sRGB).
    if (sc->format == VK_FORMAT_R16G16B16A16_SFLOAT) return 1;
    if (sc->colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT) return 2;
    if (sc->colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT) return 1;
    return srgbFmt ? 3 : 0;
}
static const char *OutName(int t)
{
    static const char *k[] = { "SDR", "HDR scRGB", "HDR10 (PQ)", "SDR (sRGB format)", "SDR shown as HDR10", "SDR (sRGB format) shown as HDR10" };
    return (t >= 0 && t <= 5) ? k[t] : "?";
}

// DXVK's dxgi.dll / d3d11.dll in the game's folder (or loaded from outside
// the system folder): the game runs through DXVK.
static bool DxvkInProcess()
{
#ifdef _WIN32
    wchar_t sys[MAX_PATH] = {}, exe[MAX_PATH] = {};
    GetSystemDirectoryW(sys, MAX_PATH);
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (wchar_t *bs = wcsrchr(exe, L'\\')) bs[1] = 0;
    for (const wchar_t *dll : { L"dxgi.dll", L"d3d11.dll" })
    {
        std::wstring f = std::wstring(exe) + dll;
        if (GetFileAttributesW(f.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
        HMODULE m = GetModuleHandleW(dll);
        wchar_t path[MAX_PATH] = {};
        if (m && GetModuleFileNameW(m, path, MAX_PATH) && _wcsnicmp(path, sys, wcslen(sys)) != 0) return true;
    }
#endif
    return false;
}

#ifdef _WIN32
// The display mode's exact refresh rate: EnumDisplaySettings gives whole numbers, so 119.88 Hz read as 119 (a strobe
// cycle of 16.81 ms against the real 16.68 ms: the frame-start search, drift detection and learned data used the wrong
// cycle). The active display path has it as a fraction (119880/1000). Falls back to the whole number.
static double ExactRefreshHz(const wchar_t *gdiName, double fallback)
{
    UINT32 np = 0, nm = 0;
    if (!gdiName || GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS || !np) return fallback;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(np);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(nm);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths.data(), &nm, modes.data(), nullptr) != ERROR_SUCCESS) return fallback;
    for (UINT32 i = 0; i < np; i++)
    {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME sn = {};
        sn.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        sn.header.size = sizeof(sn);
        sn.header.adapterId = paths[i].sourceInfo.adapterId;
        sn.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&sn.header) != ERROR_SUCCESS || wcscmp(sn.viewGdiDeviceName, gdiName) != 0) continue;
        const DISPLAYCONFIG_RATIONAL r = paths[i].targetInfo.refreshRate;
        if (r.Denominator == 0 || r.Numerator == 0) break;
        const double hz = (double)r.Numerator / r.Denominator;
        return (fallback <= 0.0 || fabs(hz - fallback) < 1.0) ? hz : fallback;
    }
    return fallback;
}

#endif

// ---------------------------------------------------------------- vblank
struct VBlank
{
#ifdef _WIN32
    // The kernel's vblank event (D3DKMT, gdi32), not DXGI: in a game run
    // through DXVK, "dxgi.dll" in the process is DXVK's. Its WaitForVBlank
    // only estimates the vblank, and its factory brings up another Vulkan
    // instance and device from inside the presenter thread (Twelve Minutes
    // crashed or froze right after BFI started).
    bool      warned = false;
    struct OpenFromName { WCHAR DeviceName[32]; UINT hAdapter; LUID AdapterLuid; UINT VidPnSourceId; };
    struct WaitVbl      { UINT hAdapter; UINT hDevice; UINT VidPnSourceId; };
    struct CloseAd      { UINT hAdapter; };
    typedef LONG (APIENTRY *PFN_Open)(OpenFromName *);
    typedef LONG (APIENTRY *PFN_Wait)(const WaitVbl *);
    typedef LONG (APIENTRY *PFN_Close)(const CloseAd *);
    PFN_Open  pOpen = nullptr;
    PFN_Wait  pWait = nullptr;
    PFN_Close pClose = nullptr;
    UINT      adapter = 0, source = 0;
    HMONITOR  monitor = nullptr;
    double    modeHz = 0.0;     // the display mode's refresh rate
    void Close()
    {
        if (adapter && pClose) { CloseAd c = { adapter }; pClose(&c); }
        adapter = 0;
    }
    void Find(void *hwnd)
    {
        HMONITOR m = hwnd ? MonitorFromWindow((HWND)hwnd, MONITOR_DEFAULTTONEAREST)
                          : MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
        if (m == monitor && adapter) return;
        Close();
        monitor = m;
        if (!pOpen)
        {
            HMODULE g = GetModuleHandleA("gdi32.dll");
            if (!g) g = LoadLibraryA("gdi32.dll");
            if (g)
            {
                pOpen  = (PFN_Open)(void *)GetProcAddress(g, "D3DKMTOpenAdapterFromGdiDisplayName");
                pWait  = (PFN_Wait)(void *)GetProcAddress(g, "D3DKMTWaitForVerticalBlankEvent");
                pClose = (PFN_Close)(void *)GetProcAddress(g, "D3DKMTCloseAdapter");
            }
            if (!pOpen || !pWait) { pOpen = nullptr; if (!warned) { warned = true; LOGW("BFI Presenter: kernel vblank functions not found -- pacing by the present queue only"); } return; }
        }
        MONITORINFOEXW mi = {};
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(m, &mi)) { if (!warned) { warned = true; LOGW("BFI Presenter: no monitor for the game's window -- pacing by the present queue only"); } return; }
        OpenFromName o = {};
        wcsncpy(o.DeviceName, mi.szDevice, 31);
        const LONG st = pOpen(&o);
        if (st != 0) { if (!warned) { warned = true; LOGW("BFI Presenter: vblank source for the game's monitor not opened (0x%08lX) -- pacing by the present queue only", (unsigned long)st); } return; }
        adapter = o.hAdapter;
        source = o.VidPnSourceId;
        DEVMODEW dm = {}; dm.dmSize = sizeof(dm);
        if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1)
            modeHz = ExactRefreshHz(mi.szDevice, (double)dm.dmDisplayFrequency);
        char name[64];
        WideCharToMultiByte(CP_UTF8, 0, mi.szDevice, -1, name, sizeof(name), nullptr, nullptr);
        LOGI("BFI Presenter: vblank pacing on %s (%.2f Hz, kernel vblank event)", name, modeHz);
    }
    bool Wait()
    {
        if (!adapter) return false;
        WaitVbl w = { adapter, 0, source };
        if (pWait(&w) == 0) return true;
        Close();                        // display changed: reopened at the next Find
        monitor = nullptr;
        return false;
    }
    void Release() { Close(); monitor = nullptr; }
#else
    // Test builds: a simulated 120 Hz vblank.
    double next = 0.0;
    double modeHz = 120.0;
    void Find(void *) {}
    bool Wait()
    {
        const double p = 1.0 / 120.0, t = Now();
        if (next < t - p) next = std::ceil(t / p) * p;
        SleepSec(next - t);
        next += p;
        return true;
    }
    void Release() {}
#endif
};

static bool KeyCombo(int vk)
{
#ifdef _WIN32
    return (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_SHIFT) & 0x8000) && (GetAsyncKeyState(vk) & 0x8000);
#else
    (void)vk;
    return false;
#endif
}

// ---------------------------------------------------------------- presenter resources
static VkShaderModule MakeShader(DeviceData *d, const uint32_t *code, size_t bytes);
static VkPipeline MakeComputePipeline(DeviceData *d, VkPipelineLayout pl, VkShaderModule cs);
#include "bfi_warp_vk.h"   // frame warp: the motion passes and the BFI shader's set 2
#include "bfi_reflex_vk.h" // the driver's Reflex behind the presenter: FrameGenReflexFix, the cost test
#include "bfi_crt_vk.h"    // CRT hand-off: CRT-Standalone's pattern after frame warp

struct PresenterRes
{
    VkRenderPass          rp = VK_NULL_HANDLE, rpMeas = VK_NULL_HANDLE;
    VkImageView           realView[kMaxImg] = {};
    VkFramebuffer         fb[kMaxImg] = {};
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslN = VK_NULL_HANDLE;   // set 1: split comparison's newest game frame (graphics and compute)
    VkDescriptorPool      dpN = VK_NULL_HANDLE;
    VkDescriptorSet       dsN[kStage] = {};
    VkPipelineLayout      pl = VK_NULL_HANDLE;
    VkShaderModule        vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE, fsMeas = VK_NULL_HANDLE;
    VkPipeline            pso = VK_NULL_HANDLE, psoMeas = VK_NULL_HANDLE;
    VkSampler             sampler = VK_NULL_HANDLE;
    VkDescriptorPool      dp = VK_NULL_HANDLE;
    VkDescriptorSet       ds[kStage] = {};
    VkCommandPool         pool = VK_NULL_HANDLE;
    VkCommandBuffer       cmd[kMaxImg] = {};
    VkFence               fence[kMaxImg] = {};
    VkSemaphore           done[kMaxImg] = {};
    VkSemaphore           acq[kMaxImg + 1] = {};
    VkImage               measImg = VK_NULL_HANDLE;
    VkDeviceMemory        measMem = VK_NULL_HANDLE;
    VkImageView           measView = VK_NULL_HANDLE;
    VkFramebuffer         measFb = VK_NULL_HANDLE;
    VkBuffer              measBuf = VK_NULL_HANDLE;
    VkDeviceMemory        measBufMem = VK_NULL_HANDLE;
    float                *measPtr = nullptr;
    VkBuffer              dumpBuf = VK_NULL_HANDLE;
    VkDeviceMemory        dumpMem = VK_NULL_HANDLE;
    uint8_t              *dumpPtr = nullptr;
    // realtime queue: compute BFI pass into 'mid', copied to the swap chain image
    bool                  rt = false;
    uint32_t              store = 0;          // Constants::store for the swap chain format
    VkCommandPool         rtPool = VK_NULL_HANDLE;
    VkCommandBuffer       rtCmd[kMaxImg] = {};
    VkDescriptorSetLayout dslC = VK_NULL_HANDLE;
    VkPipelineLayout      plC = VK_NULL_HANDLE;
    VkShaderModule        csBfi = VK_NULL_HANDLE, csMeas = VK_NULL_HANDLE;
    VkPipeline            psoC = VK_NULL_HANDLE, psoMC = VK_NULL_HANDLE;
    VkDescriptorPool      dpC = VK_NULL_HANDLE;
    VkDescriptorSet       dsC[kStage] = {}, dsM[kStage] = {};
    VkImage               mid = VK_NULL_HANDLE;
    VkDeviceMemory        midMem = VK_NULL_HANDLE;
    VkImageView           midView = VK_NULL_HANDLE;
    // RenoFX APL Limiter: apl.comp writes the frame's average into the 1x1 aplImg (binding 2 of every set, GENERAL)
    VkImage               aplImg = VK_NULL_HANDLE;
    VkDeviceMemory        aplMem = VK_NULL_HANDLE;
    VkImageView           aplView = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslA = VK_NULL_HANDLE;
    VkPipelineLayout      plA = VK_NULL_HANDLE;
    VkDescriptorPool      dpA = VK_NULL_HANDLE;
    VkDescriptorSet       dsA[kStage] = {};
    VkShaderModule        csApl = VK_NULL_HANDLE;
    VkPipeline            psoA = VK_NULL_HANDLE;   // null: the limiter is unavailable
    bool                  aplInit = false;         // aplImg moved to GENERAL
    // Frame warp (bfi_warp_vk.h) and its GPU time (timing log): four timestamps per real image -- around frame warp's
    // passes and around the BFI pass -- read back when that image's command buffer is next recorded.
    WarpVk                warp;
    CrtGpu                crt;                     // CRT hand-off (bfi_crt_vk.h)
    VkQueryPool           tsPool = VK_NULL_HANDLE;
    double                tsToMs = 0.0;
    bool                  tsPending[kMaxImg] = {}, tsPasses[kMaxImg] = {}, tsWarped[kMaxImg] = {};
    // 1.0.57: the CRT hand-off's passes, 8 timestamps per swap chain image (bfi_crt_vk.h Stamp), and which were written
    VkQueryPool           crtTsPool = VK_NULL_HANDLE;
    uint32_t              crtTsMask[kMaxImg] = {};
};

static VkRenderPass MakeRenderPass(DeviceData *d, VkFormat fmt, VkImageLayout finalLayout)
{
    VkAttachmentDescription a = {};
    a.format = fmt;
    a.samples = VK_SAMPLE_COUNT_1_BIT;
    a.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    a.finalLayout = finalLayout;
    VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = {};
    sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sp.colorAttachmentCount = 1;
    sp.pColorAttachments = &ref;
    VkSubpassDependency dep[2] = {};
    dep[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dep[0].dstSubpass = 0;
    dep[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep[0].srcAccessMask = 0;
    dep[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dep[1].srcSubpass = 0;
    dep[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dep[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep[1].dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
    dep[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dep[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    VkRenderPassCreateInfo ci = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    ci.attachmentCount = 1;
    ci.pAttachments = &a;
    ci.subpassCount = 1;
    ci.pSubpasses = &sp;
    ci.dependencyCount = 2;
    ci.pDependencies = dep;
    VkRenderPass rp = VK_NULL_HANDLE;
    if (d->CreateRenderPass(d->device, &ci, nullptr, &rp) != VK_SUCCESS) rp = VK_NULL_HANDLE;
    return rp;
}
static VkShaderModule MakeShader(DeviceData *d, const uint32_t *code, size_t bytes)
{
    VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    ci.codeSize = bytes;
    ci.pCode = code;
    VkShaderModule m = VK_NULL_HANDLE;
    if (d->CreateShaderModule(d->device, &ci, nullptr, &m) != VK_SUCCESS) m = VK_NULL_HANDLE;
    return m;
}
static VkPipeline MakePipeline(DeviceData *d, VkRenderPass rp, VkPipelineLayout pl, VkShaderModule vs, VkShaderModule fs)
{
    VkPipelineShaderStageCreateInfo st[2] = {};
    st[0].sType = st[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;   st[0].module = vs; st[0].pName = "main";
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; st[1].module = fs; st[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    vp.viewportCount = 1;
    vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState ba = {};
    ba.colorWriteMask = 0xF;
    VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    cb.attachmentCount = 1;
    cb.pAttachments = &ba;
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    ds.dynamicStateCount = 2;
    ds.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo ci = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    ci.stageCount = 2;
    ci.pStages = st;
    ci.pVertexInputState = &vi;
    ci.pInputAssemblyState = &ia;
    ci.pViewportState = &vp;
    ci.pRasterizationState = &rs;
    ci.pMultisampleState = &ms;
    ci.pColorBlendState = &cb;
    ci.pDynamicState = &ds;
    ci.layout = pl;
    ci.renderPass = rp;
    VkPipeline p = VK_NULL_HANDLE;
    if (d->CreateGraphicsPipelines(d->device, VK_NULL_HANDLE, 1, &ci, nullptr, &p) != VK_SUCCESS) p = VK_NULL_HANDLE;
    return p;
}

// Realtime queue resources: the BFI pass (and the ABL guard's measurement) as compute shaders on d->rtQueue, into a
// storage image of a format compatible with the swap chain's, then a copy into the swap chain image. Without them
// (format not covered, objects not created) the presenter keeps to its graphics queue.
static VkPipeline MakeComputePipeline(DeviceData *d, VkPipelineLayout pl, VkShaderModule cs)
{
    VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = cs;
    ci.stage.pName = "main";
    ci.layout = pl;
    VkPipeline p = VK_NULL_HANDLE;
    if (d->CreateComputePipelines(d->device, VK_NULL_HANDLE, 1, &ci, nullptr, &p) != VK_SUCCESS) p = VK_NULL_HANDLE;
    return p;
}
static void CreateRtRes(Swapchain *sc, PresenterRes &R)
{
    DeviceData *d = sc->d;
    if (!d->rtQueue || R.pso == VK_NULL_HANDLE) return;
    VkDevice dev = d->device;
    // storage format the swap chain's bytes can be copied from (same texel size), and what the shader does for it
    VkFormat mf = VK_FORMAT_UNDEFINED;
    const uint32_t *code = nullptr;
    size_t bytes = 0;
    switch (sc->realFormat)
    {
    case VK_FORMAT_R8G8B8A8_UNORM:  mf = VK_FORMAT_R8G8B8A8_UNORM; break;
    case VK_FORMAT_B8G8R8A8_UNORM:  mf = VK_FORMAT_R8G8B8A8_UNORM; R.store = 1; break;
    case VK_FORMAT_R8G8B8A8_SRGB:   mf = VK_FORMAT_R8G8B8A8_UNORM; R.store = 2; break;
    case VK_FORMAT_B8G8R8A8_SRGB:   mf = VK_FORMAT_R8G8B8A8_UNORM; R.store = 3; break;
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: mf = VK_FORMAT_A2B10G10R10_UNORM_PACK32; break;
    case VK_FORMAT_A2R10G10B10_UNORM_PACK32: mf = VK_FORMAT_A2B10G10R10_UNORM_PACK32; R.store = 1; break;
    case VK_FORMAT_R16G16B16A16_SFLOAT: mf = VK_FORMAT_R16G16B16A16_SFLOAT; break;
    default: break;
    }
    if (mf == VK_FORMAT_R8G8B8A8_UNORM) { code = kBfiComp8Spv; bytes = sizeof(kBfiComp8Spv); }
    else if (mf == VK_FORMAT_A2B10G10R10_UNORM_PACK32) { code = kBfiComp10Spv; bytes = sizeof(kBfiComp10Spv); }
    else if (mf == VK_FORMAT_R16G16B16A16_SFLOAT) { code = kBfiComp16Spv; bytes = sizeof(kBfiComp16Spv); }
    const char *why = nullptr;
    VkFormatProperties fp = {};
    if (code) d->inst->GetPhysicalDeviceFormatProperties(d->phys, mf, &fp);
    if (!code) why = "swap chain format not covered";
    else if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)) why = "no storage image support for its format";
    else if (!(sc->realUsage & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) why = "the swap chain can't be copied into";
    bool p = !why;
    if (p)
    {
        VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
        pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pci.queueFamilyIndex = d->rtFamily;
        p = d->CreateCommandPool(dev, &pci, nullptr, &R.rtPool) == VK_SUCCESS;
        VkCommandBufferAllocateInfo cai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
        cai.commandPool = R.rtPool;
        cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cai.commandBufferCount = sc->nReal;
        p = p && d->AllocateCommandBuffers(dev, &cai, R.rtCmd) == VK_SUCCESS;
        for (uint32_t i = 0; p && i < sc->nReal; i++)
            if (d->setLoaderData) d->setLoaderData(dev, R.rtCmd[i]);
    }
    if (p)
    {
        VkImageCreateInfo ici = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = mf;
        ici.extent = { sc->extent.width, sc->extent.height, 1 };
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        p = CreateImageMem(d, ici, &R.mid, &R.midMem);
        VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        vci.image = R.mid;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = mf;
        vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        p = p && d->CreateImageView(dev, &vci, nullptr, &R.midView) == VK_SUCCESS;
    }
    if (p)
    {
        VkDescriptorSetLayoutBinding b[3] = {};
        b[0].binding = 0;
        b[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b[0].descriptorCount = 1;
        b[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        b[1].binding = 1;
        b[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        b[1].descriptorCount = 1;
        b[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        b[2] = b[1];
        b[2].binding = 2;                                  // the APL Limiter's value
        VkDescriptorSetLayoutCreateInfo dli = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        dli.bindingCount = 3;
        dli.pBindings = b;
        p = d->CreateDescriptorSetLayout(dev, &dli, nullptr, &R.dslC) == VK_SUCCESS;
        VkDescriptorSetLayout sl2[3] = { R.dslC, R.dslN, R.warp.dslW };
        VkPushConstantRange pr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Constants) };
        VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        pli.setLayoutCount = 3;
        pli.pSetLayouts = sl2;
        pli.pushConstantRangeCount = 1;
        pli.pPushConstantRanges = &pr;
        p = p && d->CreatePipelineLayout(dev, &pli, nullptr, &R.plC) == VK_SUCCESS;
    }
    if (p)
    {
        R.csBfi = MakeShader(d, code, bytes);
        R.psoC = R.csBfi ? MakeComputePipeline(d, R.plC, R.csBfi) : VK_NULL_HANDLE;
        p = R.psoC != VK_NULL_HANDLE;
        if (!p) why = "its compute pipeline could not be created";
    }
    const bool meas = p && R.psoMeas && R.measView;
    if (p)
    {
        VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * kStage }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4 * kStage } };
        VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        dpi.maxSets = 2 * kStage;
        dpi.poolSizeCount = 2;
        dpi.pPoolSizes = ps;
        p = d->CreateDescriptorPool(dev, &dpi, nullptr, &R.dpC) == VK_SUCCESS;
        VkDescriptorSetLayout l[2 * kStage];
        for (uint32_t i = 0; i < 2 * kStage; i++) l[i] = R.dslC;
        VkDescriptorSet sets[2 * kStage] = {};
        VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        dai.descriptorPool = R.dpC;
        dai.descriptorSetCount = meas ? 2 * kStage : kStage;
        dai.pSetLayouts = l;
        p = p && d->AllocateDescriptorSets(dev, &dai, sets) == VK_SUCCESS;
        for (uint32_t i = 0; p && i < kStage; i++)
        {
            R.dsC[i] = sets[i];
            if (meas) R.dsM[i] = sets[kStage + i];
            for (int k = 0; k < (meas ? 2 : 1); k++)
            {
                VkDescriptorImageInfo src = { R.sampler, sc->stageView[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                VkDescriptorImageInfo dst = { VK_NULL_HANDLE, k ? R.measView : R.midView, VK_IMAGE_LAYOUT_GENERAL };
                VkDescriptorImageInfo apl = { VK_NULL_HANDLE, R.aplView, VK_IMAGE_LAYOUT_GENERAL };
                VkWriteDescriptorSet w[3] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET },
                                              { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET } };
                w[0].dstSet = w[1].dstSet = w[2].dstSet = k ? R.dsM[i] : R.dsC[i];
                w[2].dstBinding = 2;
                w[2].descriptorCount = 1;
                w[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
                w[2].pImageInfo = &apl;
                w[0].dstBinding = 0;
                w[0].descriptorCount = 1;
                w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                w[0].pImageInfo = &src;
                w[1].dstBinding = 1;
                w[1].descriptorCount = 1;
                w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
                w[1].pImageInfo = &dst;
                d->UpdateDescriptorSets(dev, 3, w, 0, nullptr);
            }
        }
    }
    if (p && meas)
    {
        R.csMeas = MakeShader(d, kMeasCompSpv, sizeof(kMeasCompSpv));
        R.psoMC = R.csMeas ? MakeComputePipeline(d, R.plC, R.csMeas) : VK_NULL_HANDLE;
    }
    if (!p)
    {
        LOGW("BFI Presenter: realtime queue not used for this swap chain (%s) -- the presenter's GPU work stays on the graphics queue",
             why ? why : "its objects could not be created");
        // only the compute objects go; DestroyPresenterRes would take everything
        if (R.rtPool) d->DestroyCommandPool(dev, R.rtPool, nullptr);
        if (R.psoC) d->DestroyPipeline(dev, R.psoC, nullptr);
        if (R.csBfi) d->DestroyShaderModule(dev, R.csBfi, nullptr);
        if (R.plC) d->DestroyPipelineLayout(dev, R.plC, nullptr);
        if (R.dslC) d->DestroyDescriptorSetLayout(dev, R.dslC, nullptr);
        if (R.dpC) d->DestroyDescriptorPool(dev, R.dpC, nullptr);
        if (R.midView) d->DestroyImageView(dev, R.midView, nullptr);
        if (R.mid) d->DestroyImage(dev, R.mid, nullptr);
        if (R.midMem) d->FreeMemory(dev, R.midMem, nullptr);
        R.rtPool = VK_NULL_HANDLE; R.psoC = VK_NULL_HANDLE; R.csBfi = VK_NULL_HANDLE; R.plC = VK_NULL_HANDLE;
        R.dslC = VK_NULL_HANDLE; R.dpC = VK_NULL_HANDLE; R.midView = VK_NULL_HANDLE; R.mid = VK_NULL_HANDLE; R.midMem = VK_NULL_HANDLE;
        R.store = 0;
        return;
    }
    if (R.psoMeas && !R.psoMC)
    {
        LOGW("BFI Presenter: ABL guard unavailable on the realtime queue (its compute pipeline could not be created)");
        d->DestroyPipeline(dev, R.psoMeas, nullptr);
        R.psoMeas = VK_NULL_HANDLE;
        R.measPtr = nullptr;
    }
    R.rt = true;
}

// Creates what the presenter needs. Returns false only if nothing can be
// shown at all; without the BFI pipeline the presenter falls back to copying
// frames straight to the screen (copy mode).
// 1.0.58: the CRT hand-off's PIPELINE for a game's frames, by its swap chain's colour space (CRT-Standalone draws an
// HDR10 game with PIPELINE 2 and an scRGB one with PIPELINE 1)
static int CrtPipeFor(const Swapchain *sc)
{
    if (sc->colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT) return 2;
    if (sc->colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT || sc->format == VK_FORMAT_R16G16B16A16_SFLOAT) return 1;
    return 0;
}
static bool CreatePresenterRes(Swapchain *sc, PresenterRes &R)
{
    DeviceData *d = sc->d;
    VkDevice dev = d->device;
    VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = d->family;
    if (d->CreateCommandPool(dev, &pci, nullptr, &R.pool) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo cai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    cai.commandPool = R.pool;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = sc->nReal;
    if (d->AllocateCommandBuffers(dev, &cai, R.cmd) != VK_SUCCESS) return false;
    for (uint32_t i = 0; i < sc->nReal; i++)
        if (d->setLoaderData) d->setLoaderData(dev, R.cmd[i]);
    VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    VkSemaphoreCreateInfo sci = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    for (uint32_t i = 0; i < sc->nReal; i++)
    {
        if (d->CreateFence(dev, &fci, nullptr, &R.fence[i]) != VK_SUCCESS) return false;
        if (d->CreateSemaphore(dev, &sci, nullptr, &R.done[i]) != VK_SUCCESS) return false;
    }
    for (uint32_t i = 0; i <= sc->nReal; i++)
        if (d->CreateSemaphore(dev, &sci, nullptr, &R.acq[i]) != VK_SUCCESS) return false;

    // BFI pipeline (optional: copy mode without it)
    bool p = true;
    R.rp = MakeRenderPass(d, sc->realFormat, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    p = R.rp != VK_NULL_HANDLE && (sc->realUsage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    for (uint32_t i = 0; p && i < sc->nReal; i++)
    {
        VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        vci.image = sc->realImg[i];
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = sc->realFormat;
        vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        p = d->CreateImageView(dev, &vci, nullptr, &R.realView[i]) == VK_SUCCESS;
        if (!p) break;
        VkFramebufferCreateInfo fbi = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
        fbi.renderPass = R.rp;
        fbi.attachmentCount = 1;
        fbi.pAttachments = &R.realView[i];
        fbi.width = sc->extent.width;
        fbi.height = sc->extent.height;
        fbi.layers = 1;
        p = d->CreateFramebuffer(dev, &fbi, nullptr, &R.fb[i]) == VK_SUCCESS;
    }
    if (p)
    {
        VkDescriptorSetLayoutBinding b[2] = {};
        b[0].binding = 0;
        b[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b[0].descriptorCount = 1;
        b[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        b[1].binding = 2;                                  // the APL Limiter's value
        b[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        b[1].descriptorCount = 1;
        b[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo dli = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        dli.bindingCount = 2;
        dli.pBindings = b;
        p = d->CreateDescriptorSetLayout(dev, &dli, nullptr, &R.dsl) == VK_SUCCESS;
    }
    if (p)
    {
        // Set 1: the split comparison's newest game frame, one set per staging slot.
        VkDescriptorSetLayoutBinding bn = {};
        bn.binding = 0;
        bn.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bn.descriptorCount = 1;
        bn.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
        VkDescriptorSetLayoutCreateInfo dln = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        dln.bindingCount = 1;
        dln.pBindings = &bn;
        p = d->CreateDescriptorSetLayout(dev, &dln, nullptr, &R.dslN) == VK_SUCCESS;
        p = p && R.warp.CreateLayout(d);                   // set 2: frame warp (bfi_warp_vk.h)
        VkDescriptorSetLayout sl2[3] = { R.dsl, R.dslN, R.warp.dslW };
        VkPushConstantRange pr = { VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Constants) };
        VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        pli.setLayoutCount = 3;
        pli.pSetLayouts = sl2;
        pli.pushConstantRangeCount = 1;
        pli.pPushConstantRanges = &pr;
        p = p && d->CreatePipelineLayout(dev, &pli, nullptr, &R.pl) == VK_SUCCESS;
    }
    if (p)
    {
        R.vs = MakeShader(d, kVertSpv, sizeof(kVertSpv));
        R.fs = MakeShader(d, kBfiSpv, sizeof(kBfiSpv));
        R.fsMeas = MakeShader(d, kMeasSpv, sizeof(kMeasSpv));
        p = R.vs && R.fs;
    }
    if (p) { R.pso = MakePipeline(d, R.rp, R.pl, R.vs, R.fs); p = R.pso != VK_NULL_HANDLE; }
    if (p)
    {
        VkSamplerCreateInfo smi = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
        smi.magFilter = smi.minFilter = VK_FILTER_NEAREST;
        smi.addressModeU = smi.addressModeV = smi.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        smi.maxLod = 0.0f;
        p = d->CreateSampler(dev, &smi, nullptr, &R.sampler) == VK_SUCCESS;
    }
    if (p)
    {
        // RenoFX APL Limiter's 1x1 value; every set points binding 2 at it
        VkImageCreateInfo ici = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R32_SFLOAT;
        ici.extent = { 1, 1, 1 };
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_STORAGE_BIT;
        p = CreateImageMem(d, ici, &R.aplImg, &R.aplMem);
        VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        vci.image = R.aplImg;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = VK_FORMAT_R32_SFLOAT;
        vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        p = p && d->CreateImageView(dev, &vci, nullptr, &R.aplView) == VK_SUCCESS;
    }
    if (p)
    {
        // its compute pass (apl.comp): runs on the presenter's queue, which needs compute (the graphics queue usually has it)
        uint32_t nf = 0;
        d->inst->GetPhysicalDeviceQueueFamilyProperties(d->phys, &nf, nullptr);
        std::vector<VkQueueFamilyProperties> fp(nf);
        if (nf) d->inst->GetPhysicalDeviceQueueFamilyProperties(d->phys, &nf, fp.data());
        const bool comp = d->family < nf && (fp[d->family].queueFlags & VK_QUEUE_COMPUTE_BIT);
        bool a = comp;
        VkDescriptorSetLayoutBinding b[2] = {};
        b[0].binding = 0;
        b[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b[0].descriptorCount = 1;
        b[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        b[1].binding = 2;
        b[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        b[1].descriptorCount = 1;
        b[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        VkDescriptorSetLayoutCreateInfo dli = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        dli.bindingCount = 2;
        dli.pBindings = b;
        a = a && d->CreateDescriptorSetLayout(dev, &dli, nullptr, &R.dslA) == VK_SUCCESS;
        VkPushConstantRange pr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Constants) };
        VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        pli.setLayoutCount = 1;
        pli.pSetLayouts = &R.dslA;
        pli.pushConstantRangeCount = 1;
        pli.pPushConstantRanges = &pr;
        a = a && d->CreatePipelineLayout(dev, &pli, nullptr, &R.plA) == VK_SUCCESS;
        VkDescriptorPoolSize aps[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kStage }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kStage } };
        VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        dpi.maxSets = kStage;
        dpi.poolSizeCount = 2;
        dpi.pPoolSizes = aps;
        a = a && d->CreateDescriptorPool(dev, &dpi, nullptr, &R.dpA) == VK_SUCCESS;
        VkDescriptorSetLayout l[kStage];
        for (uint32_t i = 0; i < kStage; i++) l[i] = R.dslA;
        VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        dai.descriptorPool = R.dpA;
        dai.descriptorSetCount = kStage;
        dai.pSetLayouts = l;
        a = a && d->AllocateDescriptorSets(dev, &dai, R.dsA) == VK_SUCCESS;
        for (uint32_t i = 0; a && i < kStage; i++)
        {
            VkDescriptorImageInfo ii[2] = { { R.sampler, sc->stageView[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                            { VK_NULL_HANDLE, R.aplView, VK_IMAGE_LAYOUT_GENERAL } };
            VkWriteDescriptorSet w[2] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET } };
            w[0].dstSet = w[1].dstSet = R.dsA[i];
            w[0].dstBinding = 0; w[0].descriptorCount = 1; w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[0].pImageInfo = &ii[0];
            w[1].dstBinding = 2; w[1].descriptorCount = 1; w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; w[1].pImageInfo = &ii[1];
            d->UpdateDescriptorSets(dev, 2, w, 0, nullptr);
        }
        if (a) R.csApl = MakeShader(d, kAplCompSpv, sizeof(kAplCompSpv));
        if (a && R.csApl) R.psoA = MakeComputePipeline(d, R.plA, R.csApl);
        if (!R.psoA)
            LOGW("BFI Presenter: RenoFX APL limiter unavailable (%s)", comp ? "its compute pass could not be created" : "the presenter queue has no compute");
    }
    if (p)
    {
        VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kStage }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kStage } };
        VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        dpi.maxSets = kStage;
        dpi.poolSizeCount = 2;
        dpi.pPoolSizes = ps;
        p = d->CreateDescriptorPool(dev, &dpi, nullptr, &R.dp) == VK_SUCCESS;
        VkDescriptorSetLayout l[kStage];
        for (uint32_t i = 0; i < kStage; i++) l[i] = R.dsl;
        VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        dai.descriptorPool = R.dp;
        dai.descriptorSetCount = kStage;
        dai.pSetLayouts = l;
        p = p && d->AllocateDescriptorSets(dev, &dai, R.ds) == VK_SUCCESS;
        for (uint32_t i = 0; p && i < kStage; i++)
        {
            VkDescriptorImageInfo ii = { R.sampler, sc->stageView[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            VkDescriptorImageInfo ai = { VK_NULL_HANDLE, R.aplView, VK_IMAGE_LAYOUT_GENERAL };
            VkWriteDescriptorSet w[2] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET } };
            w[0].dstSet = w[1].dstSet = R.ds[i];
            w[0].dstBinding = 0;
            w[0].descriptorCount = 1;
            w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w[0].pImageInfo = &ii;
            w[1].dstBinding = 2;
            w[1].descriptorCount = 1;
            w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            w[1].pImageInfo = &ai;
            d->UpdateDescriptorSets(dev, 2, w, 0, nullptr);
        }
    }
    if (p)
    {
        VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kStage };
        VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        dpi.maxSets = kStage;
        dpi.poolSizeCount = 1;
        dpi.pPoolSizes = &ps;
        p = d->CreateDescriptorPool(dev, &dpi, nullptr, &R.dpN) == VK_SUCCESS;
        VkDescriptorSetLayout l[kStage];
        for (uint32_t i = 0; i < kStage; i++) l[i] = R.dslN;
        VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        dai.descriptorPool = R.dpN;
        dai.descriptorSetCount = kStage;
        dai.pSetLayouts = l;
        p = p && d->AllocateDescriptorSets(dev, &dai, R.dsN) == VK_SUCCESS;
        for (uint32_t i = 0; p && i < kStage; i++)
        {
            VkDescriptorImageInfo ii = { R.sampler, sc->stageView[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            w.dstSet = R.dsN[i];
            w.dstBinding = 0;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w.pImageInfo = &ii;
            d->UpdateDescriptorSets(dev, 1, &w, 0, nullptr);
        }
    }
    if (p)
    {
        // Frame warp: set 2 is needed by the BFI pipelines; its passes are optional.
        // CRT hand-off: its textures first (the final one is set 2 binding 6); its passes after the realtime queue's resources
        if (g_shared.crtHandoff && !R.crt.InitImages(d, sc->extent.width, sc->extent.height, CrtPipeFor(sc)))
            LOGW("BFI Presenter: CRT hand-off: its textures could not be made -- off");
        p = R.warp.Init(d, sc->stageView, sc->gFlowView, sc->preView, sc->extent.width, sc->extent.height, R.crt.FinalView());
        if (p && !R.warp.ok) LOGW("BFI Presenter: frame warp unavailable (its compute passes could not be created)");
        if (p && R.warp.ok && !R.warp.ipOk) LOGW("BFI Presenter: frame interpolation: the passes that push the motion forward could not be made -- the search is used");
    }
    if (!p)
    {
        if (R.pso) { d->DestroyPipeline(dev, R.pso, nullptr); R.pso = VK_NULL_HANDLE; }
        LOGE("BFI Presenter: BFI pipeline unavailable -- frames are copied to the screen without BFI");
        return (sc->realUsage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) != 0 && sc->realFormat == sc->format;
    }

    if (g_dumpFrames && (sc->realUsage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
    {
        VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        bci.size = (VkDeviceSize)sc->extent.width * sc->extent.height * 8;
        bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VkMemoryRequirements mr;
        if (d->CreateBuffer(dev, &bci, nullptr, &R.dumpBuf) == VK_SUCCESS)
        {
            d->GetBufferMemoryRequirements(dev, R.dumpBuf, &mr);
            VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
            ai.allocationSize = mr.size;
            ai.memoryTypeIndex = FindMemType(d, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            if (ai.memoryTypeIndex != UINT32_MAX && d->AllocateMemory(dev, &ai, nullptr, &R.dumpMem) == VK_SUCCESS &&
                d->BindBufferMemory(dev, R.dumpBuf, R.dumpMem, 0) == VK_SUCCESS)
                d->MapMemory(dev, R.dumpMem, 0, VK_WHOLE_SIZE, 0, (void **)&R.dumpPtr);
        }
    }

    // ABL guard: 32x18 float target + host-visible readback (optional)
    bool m = R.fsMeas != VK_NULL_HANDLE;
    R.rpMeas = m ? MakeRenderPass(d, VK_FORMAT_R32_SFLOAT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) : VK_NULL_HANDLE;
    m = m && R.rpMeas;
    if (m)
    {
        VkImageCreateInfo ici = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R32_SFLOAT;
        ici.extent = { 32, 36, 1 };   // rows 18-35: RenoFX's APL Limiter
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
        m = CreateImageMem(d, ici, &R.measImg, &R.measMem);
    }
    if (m)
    {
        VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        vci.image = R.measImg;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = VK_FORMAT_R32_SFLOAT;
        vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        m = d->CreateImageView(dev, &vci, nullptr, &R.measView) == VK_SUCCESS;
    }
    if (m)
    {
        VkFramebufferCreateInfo fbi = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
        fbi.renderPass = R.rpMeas;
        fbi.attachmentCount = 1;
        fbi.pAttachments = &R.measView;
        fbi.width = 32;
        fbi.height = 36;
        fbi.layers = 1;
        m = d->CreateFramebuffer(dev, &fbi, nullptr, &R.measFb) == VK_SUCCESS;
    }
    if (m) { R.psoMeas = MakePipeline(d, R.rpMeas, R.pl, R.vs, R.fsMeas); m = R.psoMeas != VK_NULL_HANDLE; }
    if (m)
    {
        VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        bci.size = 32 * 36 * sizeof(float);
        bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        m = d->CreateBuffer(dev, &bci, nullptr, &R.measBuf) == VK_SUCCESS;
        VkMemoryRequirements mr;
        if (m) d->GetBufferMemoryRequirements(dev, R.measBuf, &mr);
        VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        if (m)
        {
            ai.allocationSize = mr.size;
            ai.memoryTypeIndex = FindMemType(d, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            m = ai.memoryTypeIndex != UINT32_MAX && d->AllocateMemory(dev, &ai, nullptr, &R.measBufMem) == VK_SUCCESS;
        }
        m = m && d->BindBufferMemory(dev, R.measBuf, R.measBufMem, 0) == VK_SUCCESS;
        m = m && d->MapMemory(dev, R.measBufMem, 0, VK_WHOLE_SIZE, 0, (void **)&R.measPtr) == VK_SUCCESS;
    }
    if (!m)
    {
        LOGW("BFI Presenter: ABL guard unavailable (could not create its measurement objects)");
        if (R.psoMeas) d->DestroyPipeline(dev, R.psoMeas, nullptr);
        R.psoMeas = VK_NULL_HANDLE;
        R.measPtr = nullptr;
    }
    CreateRtRes(sc, R);
    if (R.crt.imgOk)
    {
#ifdef _WIN64
        const bool cok = R.rt && R.crt.InitPasses(d, R.dslC, R.dslN, R.warp.dslW, (uint32_t)sizeof(Constants), sc->nReal);
        if (cok) LOGI("BFI Presenter: CRT hand-off ready: CRT-Standalone's pattern drawn after frame warp when the shader hands it off");
        else LOGW("BFI Presenter: CRT hand-off: %s -- off", R.rt ? "its passes could not be made" : "only with the realtime compute queue so far");
        if (!cok) R.crt.Release(d);
#else
        R.crt.Release(d);
#endif
    }
    // Frame warp's GPU time (timing log): timestamps on the queue the presenter records for, if it has them.
    if (d->CreateQueryPool && d->CmdWriteTimestamp && d->CmdResetQueryPool && d->GetQueryPoolResults)
    {
        uint32_t nf = 0;
        d->inst->GetPhysicalDeviceQueueFamilyProperties(d->phys, &nf, nullptr);
        std::vector<VkQueueFamilyProperties> qf(nf);
        d->inst->GetPhysicalDeviceQueueFamilyProperties(d->phys, &nf, qf.data());
        const uint32_t fam = R.rt ? d->rtFamily : d->family;
        VkPhysicalDeviceProperties pp = {};
        d->inst->GetPhysicalDeviceProperties(d->phys, &pp);
        if (fam < nf && qf[fam].timestampValidBits > 0 && pp.limits.timestampPeriod > 0.0f)
        {
            VkQueryPoolCreateInfo qi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
            qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
            qi.queryCount = 4 * kMaxImg;
            if (d->CreateQueryPool(dev, &qi, nullptr, &R.tsPool) == VK_SUCCESS) R.tsToMs = (double)pp.limits.timestampPeriod * 1e-6;
            qi.queryCount = 8 * kMaxImg;
            if (R.tsPool && d->CreateQueryPool(dev, &qi, nullptr, &R.crtTsPool) != VK_SUCCESS) R.crtTsPool = VK_NULL_HANDLE;
        }
    }
    return true;
}

static void DestroyPresenterRes(DeviceData *d, PresenterRes &R)
{
    VkDevice dev = d->device;
    R.warp.Release(d);
    R.crt.Release(d);
    if (R.tsPool && d->DestroyQueryPool) d->DestroyQueryPool(dev, R.tsPool, nullptr);
    R.tsPool = VK_NULL_HANDLE;
    if (R.crtTsPool && d->DestroyQueryPool) d->DestroyQueryPool(dev, R.crtTsPool, nullptr);
    R.crtTsPool = VK_NULL_HANDLE;
    for (uint32_t i = 0; i < kMaxImg; i++) R.crtTsMask[i] = 0;
    for (uint32_t i = 0; i < kMaxImg; i++)
    {
        if (R.fb[i]) d->DestroyFramebuffer(dev, R.fb[i], nullptr);
        if (R.realView[i]) d->DestroyImageView(dev, R.realView[i], nullptr);
        if (R.fence[i]) d->DestroyFence(dev, R.fence[i], nullptr);
        if (R.done[i]) d->DestroySemaphore(dev, R.done[i], nullptr);
    }
    for (uint32_t i = 0; i <= kMaxImg; i++)
        if (R.acq[i]) d->DestroySemaphore(dev, R.acq[i], nullptr);
    if (R.pool) d->DestroyCommandPool(dev, R.pool, nullptr);
    if (R.pso) d->DestroyPipeline(dev, R.pso, nullptr);
    if (R.psoMeas) d->DestroyPipeline(dev, R.psoMeas, nullptr);
    if (R.vs) d->DestroyShaderModule(dev, R.vs, nullptr);
    if (R.fs) d->DestroyShaderModule(dev, R.fs, nullptr);
    if (R.fsMeas) d->DestroyShaderModule(dev, R.fsMeas, nullptr);
    if (R.pl) d->DestroyPipelineLayout(dev, R.pl, nullptr);
    if (R.dsl) d->DestroyDescriptorSetLayout(dev, R.dsl, nullptr);
    if (R.dslN) d->DestroyDescriptorSetLayout(dev, R.dslN, nullptr);
    if (R.dpN) d->DestroyDescriptorPool(dev, R.dpN, nullptr);
    if (R.dp) d->DestroyDescriptorPool(dev, R.dp, nullptr);
    if (R.sampler) d->DestroySampler(dev, R.sampler, nullptr);
    if (R.rp) d->DestroyRenderPass(dev, R.rp, nullptr);
    if (R.rpMeas) d->DestroyRenderPass(dev, R.rpMeas, nullptr);
    if (R.measFb) d->DestroyFramebuffer(dev, R.measFb, nullptr);
    if (R.measView) d->DestroyImageView(dev, R.measView, nullptr);
    if (R.measImg) d->DestroyImage(dev, R.measImg, nullptr);
    if (R.measMem) d->FreeMemory(dev, R.measMem, nullptr);
    if (R.measBuf) d->DestroyBuffer(dev, R.measBuf, nullptr);
    if (R.measBufMem) d->FreeMemory(dev, R.measBufMem, nullptr);
    if (R.dumpBuf) d->DestroyBuffer(dev, R.dumpBuf, nullptr);
    if (R.dumpMem) d->FreeMemory(dev, R.dumpMem, nullptr);
    if (R.rtPool) d->DestroyCommandPool(dev, R.rtPool, nullptr);
    if (R.psoC) d->DestroyPipeline(dev, R.psoC, nullptr);
    if (R.psoMC) d->DestroyPipeline(dev, R.psoMC, nullptr);
    if (R.csBfi) d->DestroyShaderModule(dev, R.csBfi, nullptr);
    if (R.csMeas) d->DestroyShaderModule(dev, R.csMeas, nullptr);
    if (R.plC) d->DestroyPipelineLayout(dev, R.plC, nullptr);
    if (R.dslC) d->DestroyDescriptorSetLayout(dev, R.dslC, nullptr);
    if (R.dpC) d->DestroyDescriptorPool(dev, R.dpC, nullptr);
    if (R.midView) d->DestroyImageView(dev, R.midView, nullptr);
    if (R.mid) d->DestroyImage(dev, R.mid, nullptr);
    if (R.midMem) d->FreeMemory(dev, R.midMem, nullptr);
    if (R.psoA) d->DestroyPipeline(dev, R.psoA, nullptr);
    if (R.csApl) d->DestroyShaderModule(dev, R.csApl, nullptr);
    if (R.plA) d->DestroyPipelineLayout(dev, R.plA, nullptr);
    if (R.dslA) d->DestroyDescriptorSetLayout(dev, R.dslA, nullptr);
    if (R.dpA) d->DestroyDescriptorPool(dev, R.dpA, nullptr);
    if (R.aplView) d->DestroyImageView(dev, R.aplView, nullptr);
    if (R.aplImg) d->DestroyImage(dev, R.aplImg, nullptr);
    if (R.aplMem) d->FreeMemory(dev, R.aplMem, nullptr);
    R = PresenterRes();
}

// ---------------------------------------------------------------- presenter thread
static double g_lastRebuildT = -1.0e9;      // presentation recovery: when the game was last asked to rebuild
static double g_lastAutoRebuildT = -1.0e9;  // ... automatically
static double g_rebuildGap = 20.0;          // automatic rebuilds at least this far apart (doubles while they don't help)
static int    g_rebuildMisses = 0;          // automatic rebuilds in a row after which presentation slowed again within a minute
static std::atomic<int> g_crtReady{0};       // 1.0.57: the CRT hand-off's passes exist for this swap chain (they're made with it)
static bool   g_crtRebuildAsked = false;    // the swap chain was rebuilt once for a CRT hand-off turned on while the game ran

// The game's video memory use and budget, in MB (common/bfi_vram.h: the kernel, D3DKMT).
static bool VramMB(double &use, double &budget)
{
    bool unavailable = false;
    const bool ok = bfi_vram::Query(use, budget, &unavailable);
    if (unavailable) LOGI("BFI Presenter: video memory use not available (D3DKMT)");
    return ok;
}

#ifdef _WIN32
// ---------------------------------------------------------------- learned per game
// LearnPerGame: what the automatic frame cap finds for a game -- one game frame per strobe cycle or the Refresh rate,
// and the frame start time -- is kept in BFIPresenter_learned.ini next to BFIPresenter.ini, one section per game, and
// the next session starts from it instead of finding it again (seconds of uneven frames before the cap steps down,
// about 27 s for the frame start). The section is the executable and the window title without digits, so each game
// of an emulator gets its own and fps counters or version numbers in a title don't make new ones. Used only at the same
// refresh rate and frames per strobe cycle; what is learned is still checked as usual (tries at Refresh rate, a new
// search after lost frames) and saved again when it changes. The file and the window title are read on a helper
// thread: file access on the presenter's thread could miss a refresh, and GetWindowText waits on a hung window.
struct LearnRec
{
    int    down = -1;       // 1 = one game frame per strobe cycle, 0 = Refresh rate, -1 = not known
    double fsMs = 0.0;      // frame start: > 0 the start time found (ms), -2 not needed, -3 the game runs slower than the strobe, 0 not known
    double bestMs = 0.0;    // release -> flash at that start time
    double hz = 0.0;        // the refresh rate and frames per strobe cycle it was learned at
    int    frames = 0;
    // The Reflex frame limit at the game's sleep (LearnReflexStart, as DX 1.0.43): where in the strobe cycle its frames start
    // once the alignment has settled, the margin it settled with, and the frame-generation factor that was for.
    double rfxMs = -1.0;        // start in the strobe cycle (ms), -1 not known
    double rfxMarginMs = 0.0;   // frames ready this long before the pick
    int    rfxFg = 0;           // 1 = no frame generation, 2-4 = its factor
    int    rfxGaveUp = 0;       // 1 = the alignment went round the strobe cycle (the game's frames don't follow it)
    // Frame interpolation, Automatic (1.0.51): it settled on even pacing in an earlier session -- the next one starts on it.
    // Not tied to the refresh rate; written on its own (g_learnIpEven).
    int    ipEven = 0;
    int    tuneDil = 0;     // FrameWarpSelfTune = 2 (1.0.76 test): the Edge dilation it settled on, half texels + 1 (0 = none)
};
static SRWLOCK     g_learnLock = SRWLOCK_INIT;
static std::string g_learnKey;          // section in use ("" = none read yet)
static LearnRec    g_learnRead;         // what the file had for it
static int         g_learnGen = 0;      // bumped each time the section is read
static LearnRec    g_learnOut;          // to be written to it
static bool        g_learnDirty = false;
// "Forget this game" in the overlay: the helper thread deletes the game's section, the presenter starts over.
static std::atomic<bool> g_learnForgetFile{false}, g_learnForgetNow{false};
static std::atomic<int>  g_learnIpEven{-1};   // to write: 1 = InterpolationEvenPacing, 0 = removed, -1 = nothing
static std::atomic<int>  g_learnTuneDil{-1};  // to write: SelfTuneDilateHalf (half texels + 1), -1 = nothing
static std::atomic<int>  g_tuneDilRead{0};    // read for this game (half texels + 1, 0 = none): the self-tune starts there

static void LearnPost(const LearnRec &r)
{
    AcquireSRWLockExclusive(&g_learnLock);
    g_learnOut = r;
    g_learnDirty = true;
    ReleaseSRWLockExclusive(&g_learnLock);
}

// The section read last, if newer than seenGen; returns its generation.
static int LearnFetch(int seenGen, LearnRec &r)
{
    AcquireSRWLockShared(&g_learnLock);
    const int g = g_learnGen;
    if (g != seenGen) r = g_learnRead;
    ReleaseSRWLockShared(&g_learnLock);
    return g;
}

static std::string LearnKeyFor(const char *exe, HWND wnd)
{
    typedef int (WINAPI *PFN_InternalGetWindowText)(HWND, LPWSTR, int);
    static PFN_InternalGetWindowText igwt =
        (PFN_InternalGetWindowText)(void *)GetProcAddress(GetModuleHandleA("user32.dll"), "InternalGetWindowText");
    char title[512] = "";
    if (wnd)
    {
        wchar_t w[256] = L"";
        int n = igwt ? igwt(wnd, w, 256) : 0;
        // Fallback (InternalGetWindowText missing or empty): WM_GETTEXT, given up on a hung window.
        DWORD_PTR got = 0;
        if (n <= 0 && SendMessageTimeoutW(wnd, WM_GETTEXT, 256, (LPARAM)w, SMTO_ABORTIFHUNG | SMTO_BLOCK, 200, &got)) n = (int)got;
        if (n > 0) { w[255] = 0; WideCharToMultiByte(CP_UTF8, 0, w, -1, title, sizeof(title), nullptr, nullptr); }
    }
    std::string t;
    for (const unsigned char *p = (const unsigned char *)title; *p; p++)
    {
        const unsigned char ch = *p;
        if (ch >= 0x80 || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || ch == '\'' || ch == '&' || ch == '-') t += (char)ch;
        else if (!t.empty() && t.back() != ' ') t += ' ';
    }
    while (!t.empty() && (t.back() == ' ' || t.back() == '-')) t.pop_back();
    // Short runs of a-f left from a build hash once its digits are gone (shadPS4: "WIP main 4d5a..." -> "d a") change with
    // every build of the emulator: dropped, so its games keep their sections across updates.
    {
        std::string out, tok;
        auto flush = [&]()
        {
            bool hex = !tok.empty() && tok.size() <= 3;
            for (char c : tok) if (c < 'a' || c > 'f') { hex = false; break; }
            if (!tok.empty() && !hex) { if (!out.empty()) out += ' '; out += tok; }
            tok.clear();
        };
        for (char c : t) { if (c == ' ') flush(); else tok += c; }
        flush();
        t = out;
    }
    if (t.size() > 100) t.resize(100);
    std::string k = exe;
    if (!t.empty()) k += " - " + t;
    return k;
}

// Helper thread, every 2 s: writes what the presenter posted, then reads the section again when the game (its window
// title) changed.
static void LearnTick(const char *path, const char *exe, HWND wnd)
{
    const std::string key = LearnKeyFor(exe, wnd);
    const bool forget = g_learnForgetFile.exchange(false);
    const int ipEven = g_learnIpEven.exchange(-1);
    const int tuneDil = g_learnTuneDil.exchange(-1);
    AcquireSRWLockExclusive(&g_learnLock);
    const bool dirty = g_learnDirty && !forget;
    const LearnRec out = g_learnOut;
    const std::string cur = g_learnKey;
    g_learnDirty = false;
    ReleaseSRWLockExclusive(&g_learnLock);
    char b[64];
    if (ipEven >= 0 && !cur.empty() && !forget)
        WritePrivateProfileStringA(cur.c_str(), "InterpolationEvenPacing", ipEven ? "1" : nullptr, path);
    if (tuneDil >= 0 && !cur.empty() && !forget)
    {
        char tb[8]; snprintf(tb, sizeof(tb), "%d", tuneDil);
        WritePrivateProfileStringA(cur.c_str(), "SelfTuneDilateHalf", tuneDil ? tb : nullptr, path);
    }
    if (dirty && !cur.empty())
    {
        const char *sec = cur.c_str();
        // Whole numbers (us, mHz): a game that sets its own locale reads "120.000" as 120 thousand or 120.
        snprintf(b, sizeof(b), "%d", out.down);                               WritePrivateProfileStringA(sec, "OneFramePerCycle", b, path);
        snprintf(b, sizeof(b), "%ld", (long)std::lround(out.fsMs * 1000.0));   WritePrivateProfileStringA(sec, "FrameStartUs", b, path);
        snprintf(b, sizeof(b), "%ld", (long)std::lround(out.bestMs * 1000.0)); WritePrivateProfileStringA(sec, "ReleaseToFlashUs", b, path);
        snprintf(b, sizeof(b), "%ld", (long)std::lround(out.hz * 1000.0));     WritePrivateProfileStringA(sec, "RefreshMilliHz", b, path);
        snprintf(b, sizeof(b), "%d", out.frames);                             WritePrivateProfileStringA(sec, "Frames", b, path);
        if (out.rfxMs >= 0.0)
        {
            snprintf(b, sizeof(b), "%ld", (long)std::lround(out.rfxMs * 1000.0));       WritePrivateProfileStringA(sec, "ReflexStartUs", b, path);
            snprintf(b, sizeof(b), "%ld", (long)std::lround(out.rfxMarginMs * 1000.0)); WritePrivateProfileStringA(sec, "ReflexMarginUs", b, path);
            snprintf(b, sizeof(b), "%d", out.rfxFg);                                    WritePrivateProfileStringA(sec, "ReflexFrameGen", b, path);
        }
        if (out.rfxGaveUp) WritePrivateProfileStringA(sec, "ReflexAlignGaveUp", "1", path);
    }
    if (forget && !cur.empty())
    {
        WritePrivateProfileStringA(cur.c_str(), nullptr, nullptr, path);     // the whole section
        AcquireSRWLockExclusive(&g_learnLock);
        g_learnRead = LearnRec();
        g_learnGen++;
        ReleaseSRWLockExclusive(&g_learnLock);
    }
    if (key == cur) return;
    LearnRec r;
    const char *sec = key.c_str();
    // GetPrivateProfileInt returns 0 for negative values: read as text.
    auto get = [&](const char *name, long def) -> long
    {
        char v[32];
        GetPrivateProfileStringA(sec, name, "", v, sizeof(v), path);
        char *end = nullptr;
        const long x = strtol(v, &end, 10);
        return end && end != v ? x : def;
    };
    r.frames = (int)get("Frames", 0);
    if (r.frames > 0)
    {
        r.down   = (int)get("OneFramePerCycle", -1);
        r.fsMs   = get("FrameStartUs", 0) / 1000.0;
        r.bestMs = get("ReleaseToFlashUs", 0) / 1000.0;
        r.hz     = get("RefreshMilliHz", 0) / 1000.0;
        r.rfxMs       = get("ReflexStartUs", -1000) / 1000.0;
        r.rfxMarginMs = get("ReflexMarginUs", 0) / 1000.0;
        r.rfxFg       = (int)get("ReflexFrameGen", 0);
    }
    r.rfxGaveUp = (int)get("ReflexAlignGaveUp", 0);
    r.ipEven = (int)get("InterpolationEvenPacing", 0);
    r.tuneDil = (int)get("SelfTuneDilateHalf", 0);
    AcquireSRWLockExclusive(&g_learnLock);
    g_learnKey = key;
    g_learnRead = r;
    g_learnGen++;
    g_learnDirty = false;     // posted for the previous game: the presenter posts again for this one
    ReleaseSRWLockExclusive(&g_learnLock);
}
#else
struct LearnRec { int down = -1; double fsMs = 0.0, bestMs = 0.0, hz = 0.0; int frames = 0; double rfxMs = -1.0, rfxMarginMs = 0.0; int rfxFg = 0, rfxGaveUp = 0, ipEven = 0, tuneDil = 0; };
static void LearnPost(const LearnRec &) {}
static int LearnFetch(int, LearnRec &) { return 0; }
static std::atomic<bool> g_learnForgetFile{false}, g_learnForgetNow{false};
static std::atomic<int>  g_learnIpEven{-1};   // to write: 1 = InterpolationEvenPacing, 0 = removed, -1 = nothing
static std::atomic<int>  g_learnTuneDil{-1};  // to write: SelfTuneDilateHalf (half texels + 1), -1 = nothing
static std::atomic<int>  g_tuneDilRead{0};    // read for this game (half texels + 1, 0 = none): the self-tune starts there
#endif

#ifdef _WIN32
// The presenter thread first, as Blur Busters advises: a late strobe flickers, a late game frame is only a stutter.
// 1. Out of Windows' power throttling (EcoQoS): on laptops and in Balanced power plans Windows can run a thread at
//    reduced clock speed; the presenter wakes every refresh and must not be slowed. No administrator rights needed.
// 2. Registered with the Multimedia Class Scheduler (MMCSS, "Games" task, high): the scheduler audio and DWM use,
//    which raises the thread above every normal thread while it keeps to its share (PresenterThreadBoost=0: off).
static void BoostPresenterThread(bool mmcss, const char *who)
{
    struct PowerThrottling { ULONG version, controlMask, stateMask; };
    typedef BOOL (WINAPI *SetThreadInformation_t)(HANDLE, int, LPVOID, DWORD);
    bool ecoOff = false, mm = false;
    if (auto sti = (SetThreadInformation_t)(void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadInformation"))
    {
        PowerThrottling ps = { 1, 0x1 /*EXECUTION_SPEED*/, 0 /*off*/ };
        ecoOff = sti(GetCurrentThread(), 3 /*ThreadPowerThrottling*/, &ps, sizeof(ps)) != FALSE;
    }
    if (mmcss)
    {
        typedef HANDLE (WINAPI *AvSet_t)(LPCWSTR, LPDWORD);
        typedef BOOL (WINAPI *AvPrio_t)(HANDLE, int);
        if (HMODULE av = LoadLibraryW(L"avrt.dll"))
        {
            auto set = (AvSet_t)(void *)GetProcAddress(av, "AvSetMmThreadCharacteristicsW");
            auto prio = (AvPrio_t)(void *)GetProcAddress(av, "AvSetMmThreadPriority");
            DWORD idx = 0;
            HANDLE h = set ? set(L"Games", &idx) : nullptr;
            if (h) { mm = true; if (prio) prio(h, 1 /*AVRT_PRIORITY_HIGH*/); }
        }
    }
    LOGI("BFI Presenter: %s thread: power throttling %s, multimedia scheduler %s", who, ecoOff ? "off" : "unchanged",
         !mmcss ? "off (PresenterThreadBoost=0)" : mm ? "on (Games, high)" : "not available");
}

#endif

static void PresenterThread(Swapchain *sc)
{
    DeviceData *d = sc->d;
    VkDevice dev = d->device;
    PresenterRes R;
    const bool ok = CreatePresenterRes(sc, R);
    const bool copyMode = ok && R.pso == VK_NULL_HANDLE;
    if (!ok)
    {
        LOGE("BFI Presenter: presenter could not start -- nothing can be shown");
        DestroyPresenterRes(d, R);
        sc->failed.store(true);
        sc->running.store(false);
        sc->tickCv.notify_all();
        return;
    }
    VBlank vb;
    vb.Find(sc->hwnd);
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    {
        bool mm;
        { std::lock_guard<std::mutex> l(g_cfgLock); mm = g_shared.threadBoost != 0; }
        BoostPresenterThread(mm, "presenter");
    }
#endif
    const double runStartT = Now();     // automatic frame cap: no step down in the first seconds (warm-up, intros)
    LOGI("BFI Presenter: presenter running (%s, %s queue, %u real images)", copyMode ? "copy mode" : R.rt ? "BFI, compute" : "BFI",
         R.rt ? (d->rtPrio == VK_QUEUE_GLOBAL_PRIORITY_REALTIME_KHR ? "global realtime" : d->rtPrio ? "high-priority" : "own compute") :
         d->sharedQueue ? "the game's" : "its own", sc->nReal);
    {
        std::lock_guard<std::mutex> l(g_cfgLock);
        g_status.running = 1;
        if (R.rt)
            snprintf(g_status.queueInfo, sizeof(g_status.queueInfo), "%s (compute family %u%s)",
                     d->rtPrio == VK_QUEUE_GLOBAL_PRIORITY_REALTIME_KHR ? "global realtime" : d->rtPrio ? "global high" :
                     "normal, own compute queue", d->rtFamily, sc->rtPresent ? "" : ", presented on the graphics queue");
        else
            snprintf(g_status.queueInfo, sizeof(g_status.queueInfo), "%s", d->sharedQueue ? "the game's graphics queue (shared)" : "normal (graphics queue)");
    }

    Settings s;
    {
        std::lock_guard<std::mutex> l(g_cfgLock);
        s = g_shared;
    }
    uint64_t presents = 0, lastShownId = 0, presSub = 0, measSub = 0;
    // LCD phase swap: refreshes held back from the strobe count (see the DX add-on).
    uint64_t phaseShift = 0;
    double   lastPhaseSwapT = 0.0;
    int      swapState = 0;          // 0 idle, 1 fading to the steady picture, 2 fading back
    float    soften = 0.0f;          // current fade (0 = full strobe, 1 = steady average)
    double   gradPhase = 0.0;        // LCD gradual saver: lit window start within the first sub-frame, 0..1
    double   gradHold = -1.0;        // LCD gradual saver at 2 frames: refreshes left to hold sharp (-1 = start a hold)
    uint64_t bufSub[kMaxImg] = {}, bufFrame[kMaxImg] = {}, bufFrame2[kMaxImg] = {};
    Constants bufConst[kMaxImg] = {};
    bool bufValid[kMaxImg] = {};
    uint32_t acqIdx = 0;
    int secFrameRepeats = 0, secFrameSkips = 0, extraCycles = 0, secReused = 0;
    int secPicRepeats = 0, cycPicRep = 0, secIpBetween = 0;
    // Even pacing by time (1.0.53 test): each strobe cycle shows the moment ipD behind now, placed between the two frames
    // whose times (when the game presented them) are around it. Uncharted's frames came 16 or 25 ms apart (the cap's
    // 120 Hz grid) and each carries the motion of its own gap; spaced by frame number, steps alternated fast and slow.
    double ipD = 0.0, ipT = 0.0, ipLagHist[120] = {}, ipDSum = 0.0, ipGapSum = 0.0, ipGapMax = 0.0;
    int    ipLagN = 0, ipLagAt = 0, ipDN = 0, ipGapN = 0, ipStalls = 0, ipResyncs = 0; double picShownP = -1.0;   // the same picture lit again (as DX)
    int secRepU = 0, secSkipU = 0;      // strobe cycles short of / ahead of the expected step (DX12 add-on v0.78)
    // Frame start timing (automatic frame cap): new game frames lit this second, their release -> flash, and how long
    // each was ready before the pick.
    int secRelN = 0, secReadyN = 0;
    double secRelSum = 0.0, secReady[256];
    int fsAheadSeen = 0;   // frames ahead the frame-start check/search began at
    int fsState = 0, fsSecs = 0, fsIdx = 0, fsN = 8, fsBad = 0, fsTight = 0, fsBaseN = 0, fsShown = 0, fsRelN = 0, fsRep = 0;
    double fsBackMs = 0.0;   // moved earlier since the start time was found (DX 1.0.44)
    double fsLeadCur = 0.0, fsStart = 0.0, fsBestMs = 0.0, fsDoneT = -1.0, fsDeclT = -1e9, fsOffT = -1e9, fsKeptLead = -1.0,
           fsBaseRel = 0.0, fsBaseP10 = 1.0, fsRel = 0.0, fsSlack = 1.0, fsScore[16] = {}, fsRelK[16] = {}, fsSlackK[16] = {};
    int fsShownK[16] = {};
    // Learned per game (LearnPerGame): read on the helper thread, applied after 5 s with the automatic cap in use (so
    // frame generation and doubled presents are known first).
    LearnRec learnRead, learnMine;
    // A remembered one-frame-per-strobe-cycle cap waiting to be applied: the game runs at the Refresh cap meanwhile and
    // misses strobe cycles, which aren't counted toward frames ahead (Shadow of the Tomb Raider: frames ahead went to 2
    // a second before the remembered cap came on).
    bool learnHoldAhead = false;
    int learnGen = 0, learnWarm = 0, learnSavedDown = -1;
    bool learnApply = false;
    double fsFpsSum = 0.0; int fsFpsN = 0; bool fsDriftLogged = false;   // the game's rate against the strobe's, over 30 s
    double llStep = 0.0;                // recent game frames per strobe cycle
    // Queue one refresh ahead: one extra refresh is presented right after a
    // vblank ("prime"), so the display always has the next refresh queued and
    // a draw delayed by the game's GPU work (Indiana Jones: the present call
    // blocked a refresh ~10 times a minute -- a held lit or dark refresh, a
    // flash) is covered. The 3-image FIFO swap chain caps the depth; if a
    // present blocks anyway the queue is deeper than wanted and one tick is
    // skipped, and after a missed tick the extra refresh is primed again.
    bool qaPrimed = false, qaSkipWait = false, qaSkipNext = false;
    // QueueDarkRefresh (as the DX add-on, 1.0.43): the refresh after the lit one shows the same game frame, so it is drawn
    // and presented right after the lit refresh instead of one vblank later. A stall while it is drawn then has two
    // refreshes of room instead of one, and the lit refresh's pick doesn't move: no added latency.
    bool pairNext = false, pairWaited = false, pairOff = false;
    double pairVbT = 0.0, pairLitPresS = 0.0, pairStartT = 0.0, pairRetryT = 0.0, pairDrainT = -10.0;
    int pairBlocked = 0, pairSeen = 0, pairLogs = 0, pairBadWins = 0, pairRetries = 0, pairDrains = 0;
    int  secQaSkips = 0, secQaPrimes = 0;
    int autoAhead = 1, missSecs = 0, spareSecs = 0;
    double fseRetryT = 0.0; int fseShown = -2;
    // presentation health: slow image returns per second, automatic rebuild
    int slowCount = 0, slowLate = 0, slowRun = 0, goodRun = 0, lastSlow = 0; bool kMark = false, markReq = false;
    bool afterRebuild = Now() - g_lastRebuildT < 20.0, rebuildReq = false, kRebuild = false;
    double slowSecT = Now();
    // Uneven strobe cycles over the last 30 seconds (one count per second), so
    // scattered repeat-then-skip hiccups bring 2 frames ahead back as well as a
    // run of bad seconds (e.g. ~16 a minute at 1, none at 2).
    int repWin[30] = {}, repIdx = 0, repSum = 0, repSecsRun = 0;   // repSecsRun: the first seconds (loading) don't count
    int lastOutType = -1, lastShown = -1;
    double ceilNow = -1.0, ceilTarget = -1.0, litAvg = -1.0, rawAvg = -1.0, ablSolve = -1.0, ablT = Now(), ablLowT = 0.0;
    double aplNow = -1.0;           // RenoFX APL Limiter: the last measured scene average (0..1 of SDR white), overlay only
    float  lastAplCut = 0.0f;
    bool   aplOn = false;
    uint64_t aplFrameId = ~0ull;    // the game frame aplImg was measured from
    double aheadDropT = -1.0;
    bool aheadLocked = false;
    double lastT = Now(), secStart = Now(), ageSum = 0.0;
    int secPresents = 0, secLate = 0;
    static ClockDrift drift;        // the game's own clock against the display's (ICO at 59.94 fps on 120 Hz); kept across rebuilds
    double secPhC = 0.0, secPhS = 0.0; int secPhN = 0;
    int exactProbes = 0;            // automatic frame cap: tries at Refresh in a row that came back at exactly the strobe rate
    int limitSecs = 0;
    bool limitLogged = false;
    double lateTimes[4] = {};
    int lateIdx = 0;
    // 1.0.55: the hitch guard's missed refreshes -- a vblank the presenter didn't present for, or a present made after
    // the vblank it was meant for (not the loop taking over 1.5 refreshes, which a slow submit does while still in time)
    double hgMissTimes[4] = {};
    int hgMissIdx = 0;
    double hgLastVbT = 0.0;
    bool hgPairSince = false;   // a queued refresh since that vblank: two refreshes covered, the next wait is two vblanks on
    double lastNewFrameT = 0.0, hitchUntil = 0.0;
    bool hitchPaused = false;
    bool secStalled = false;                 // the game stalled (loading) during this second
    int flashWin[10] = {}, flashIdx = 0;     // seconds with missed refreshes, outside loading
    double flashLastT = -1e9;
    bool flashOn = false;
    // 1.0.57 (as DX): the presenter's waits behind GPU work (its buffer's fence), and Queue one refresh ahead automatic
    int secGpuStalls = 0, gpuStallWin[10] = {}, gpuStallIdx = 0;
    double secGpuWaitMax = 0.0, gpuWaitWin[10] = {};
    double gpuLoadWin[10] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };
    bool qaAuto = false;
    int qaSetting = 0;
    double qaLastNeedT = 0.0, qaOnT = 0.0;
    // Automatic frame cap (as the DX add-on): at the Refresh cap, one game frame per
    // strobe cycle while the game can't hold the refresh rate. Back to Refresh after a
    // short try that holds the refresh rate (tries 30 s, 60 s, then every 120 s).
    int capDownSecs = 0, probeSecs = 0, probeGood = 0, userCap = 1;
    float autoFpsNow = 0.0f, userCapFps = 45.0f;   // 1.0.74: the automatic frame rate cap's rate; the slider's (its ceiling)
    double capSwitchT = -100.0, probeWait = 30.0, capUpT = -100.0;
    bool capProbe = false, fgWas = false, rfxFgKnown = false;   // rfxFgKnown: the Reflex frame counts have agreed for 3 s
    bool kb = false, km = false, kr = false, krs = false, ksp = false, kosd = false, kwarp = false;
    // Frame warp (as in the DX add-on): how far ahead each strobe cycle shows its frame, the frame shown before it
    // (kept in the ring), and its GPU time for the timing log.
    WarpClock warpClock;
    HalfLater half;                          // Halfway (FrameWarpHalfway, 1.0.80)
    double   warpAhead = 0.0;
    int      warpPrev = -1;
    uint64_t warpPrevId = 0;
    bool     warpPrevReady = false, cycleStartW = false;
    float    secDilAhead = 0.0f;                 // 1.0.58: the most a frame was moved by the game's motion this second
    int      secWarpCycles = 0, secWarpGame = 0, secWarpCut = 0;   // per second: cycles moved, of them with the game's motion; paused at cuts
    int      secWarpLb = 0, secWarpHeld = 0, winWarpLb = 0, winWarpHeld = 0;   // ... in letterboxed cutscenes; repeats held by the guard
    bool     cycRepeatW = false;          // this strobe cycle repeats the frame shown before
    uint8_t  warpRepHist = 0; int warpRepHistN = 0;   // the warp guard: the last 8 filled repeats, bit set = drawn too late for its refresh
    double   warpRepHoldT = -1.0, warpRepHoldS = 30.0;
    double   secWarpSum = 0.0;
    // Frame interpolation while frames are missing (as dx/bfi_presenter.cpp, 1.0.51): one game frame behind from the first
    // missing frame, each strobe cycle at ipP (frame ids) -- on a frame as rendered, else drawn between it and the next.
    bool     ipOn = false, ipCycle = false, ipEven = false;
    double   ipP = 0.0, ipRate = 1.0, ipRateSlow = 1.0, ipFullT = 0.0, ipEvenT = 0.0, ipLogT = 0.0;
    uint64_t ipNewestSeen = 0, ipA = 0;
    int      ipSlotA = -1, ipCycles = 0, ipAsIs = 0, ipEnters = 0, ipTwoBehind = 0;
    float    ipF = 0.0f;
    // i2 (as DX i6): Automatic holds even pacing longer and stays on it from the third switch; the switch back lands on a
    // frame as rendered; leaving waits longer each time it is needed again within 30 s
    double   ipBackT = 0.0, ipLeaveT = 0.0, ipExitT = 0.0, ipExitNeed = 10.0;
    bool     ipLeaving = false, ipEvenStick = false, ipLearnedEven = false, ipLearnChecked = false;
    double ipStickHiT = 0.0;   // even pacing kept: since when the game has held 0.95 or more (or needed no interpolation)
    int      ipToEven = 0;
    int      winWarpCut = 0; double winCutT = 0.0;
    double   tsPassMs = -1.0, tsDrawMs = -1.0;   // the last GPU times read back (timing log)
    double   tsCrtMs = -1.0;                     // 1.0.57: the CRT hand-off's passes together, the last read back
    double   crtPassSum[8] = {}, crtLogT = 0.0;  // ... per pass over 10 s (logged)
    int      crtPassCnt[8] = {}, crtFramesTimed = 0;
    int      tsDrawWarped = 0;
    FILE *logf = nullptr;
    double monitorCheckT = Now();
    int dumpLeft = g_dumpFrames;

    while (!sc->stopReq.load())
    {
        // hotkeys (edge-triggered) act on the shared settings
        const bool b = KeyCombo('B'), m = KeyCombo('M'), r = KeyCombo('R'), rs = KeyCombo('S'), sp = KeyCombo('C'), ko = KeyCombo('F'), kz = KeyCombo('Z');
        {
            // Ctrl+Shift+W: frame warp on / off
            const bool kw = KeyCombo('W');
            if (kw && !kwarp)
            {
                int fw;
                {
                    std::lock_guard<std::mutex> l(g_cfgLock);
                    g_shared.frameWarp = g_shared.frameWarp ? 0 : 1;
                    fw = g_shared.frameWarp;
                }
                LOGI("BFI Presenter: frame warp %s (Ctrl+Shift+W)", fw ? "on" : "off");
            }
            kwarp = kw;
        }
        {
            // Ctrl+Shift+T: cost test (test, bfi_reflex_vk.h)
            static bool ktPrev = false;
            const bool kt = KeyCombo('T');
            if (kt && !ktPrev) cost::asked = true;
            ktPrev = kt;
        }
        if ((b && !kb) || (m && !km) || (rs && !krs) || (sp && !ksp) || (ko && !kosd))
        {
            std::lock_guard<std::mutex> l(g_cfgLock);
            if (ko && !kosd) g_shared.osd = !g_shared.osd;
            if (b && !kb) g_shared.enabled = !g_shared.enabled;
            if (m && !km) g_shared.method = !g_shared.method;
            if (rs && !krs) g_shared.rolling = !g_shared.rolling;
            if (sp && !ksp) g_shared.split = !g_shared.split;
        }
        krs = rs; ksp = sp; kosd = ko;
        {
            // Ctrl+Shift+Z: the OSD's totals start again
            static bool kzPrev = false;
            if (kz && !kzPrev) { Osd::ResetTotals(Now()); LOGI("BFI Presenter: OSD totals reset"); }
            kzPrev = kz;
        }
        if (r && !kr) { LoadShared(); LOGI("BFI Presenter: settings reloaded"); }
        // BFIPresenter.ini edited while the game runs (no ReShade overlay in the game): picked up within a second.
        {
            static IniSync::Watch watch;
            const bool ch = watch.Changed(g_iniPath.c_str(), Now());
            bool on;
            { std::lock_guard<std::mutex> l(g_cfgLock); on = g_shared.autoReload != 0; }
            if (on && (ch || g_iniAgain.load())) { g_iniAgain = false; MergeIni(); }
        }
        kb = b; km = m; kr = r;
        {
            std::lock_guard<std::mutex> l(g_cfgLock);
            s = g_shared;
        }
        qaSetting = s.queueAhead;
        if (s.queueAhead == 2) s.queueAhead = qaAuto ? 1 : 0;   // automatic (1.0.57): the rest of the loop sees on or off
        // BFI off: a plain presenter, a new game frame every refresh. Kept at
        // the strobe's cycle, every second frame of a 120 fps game was dropped
        // and each shown twice (60 Hz motion), which also made a CRT shader's
        // own BFI flicker (Twelve Minutes).
        if (!s.enabled) s.frames = 1;
        userCap = s.gameCap;
        if (s.autoCap && userCap == 1 && sc->autoCapDown.load() && s.frames >= 2) s.gameCap = 4;
        userCapFps = s.capFps;
        if (userCap == 6 && s.capFpsAuto && autoFpsNow > 0.0f) s.capFps = autoFpsNow;
        // t15: at the top rate (the strobe rate) the game is capped as one frame per strobe cycle, the cap counted on the presenter's
        // refreshes -- the frame rate cap at 60 fps held after the present on the PC's clock read 53-56 fps and stepped down to 48 where
        // Refresh rate held a straight 60 (DriveClub-PC)
        if (userCap == 6 && s.capFpsAuto && g_autoTop.load()) s.gameCap = 4;

        // timing log: a new time-stamped file each time it is switched on
        if (s.log && !logf)
        {
            time_t now = time(nullptr);
            struct tm lt;
#ifdef _WIN32
            localtime_s(&lt, &now);
#else
            localtime_r(&now, &lt);
#endif
            char name[96];
            snprintf(name, sizeof(name), "BFIPresenterVK_log_%04d%02d%02d_%02d%02d%02d.csv", lt.tm_year + 1900, lt.tm_mon + 1,
                     lt.tm_mday, lt.tm_hour, lt.tm_min, lt.tm_sec);
            std::string path = g_outDir + name;
            logf = fopen(path.c_str(), "w");
            if (logf)
            {
                fprintf(logf, "time_ms,present,slot,frame_id,frame_age_ms,interval_ms,bfi,method,frames,gain,floor,rolloff,"
                              "pacing,cap,ahead,vblank,wait_vblank_ms,acquire_ms,wait_gpu_ms,submit_ms,present_ms,reused,"
                              "hitch_paused,ceiling_nits,lit_avg_nits,raw_avg_nits,lr_state,lr_lead_ms,lr_est_ms,lr_margin_ms,queue_ahead,smooth_catchup,"
                              "release_to_flash_ms,ready_before_pick_ms,warp_ahead,warp_pass_gpu_ms,draw_gpu_ms,draw_was_warped,ip,pic_rep,ip_pos,gpu_load,gpu_stalls_10s,queue_ahead_auto,crt_gpu_ms,cap_fps,cap_fps_auto\n");
                LOGI("BFI Presenter: timing log started: %s", path.c_str());
            }
        }
        else if (!s.log && logf)
        {
            fclose(logf);
            logf = nullptr;
            LOGI("BFI Presenter: timing log stopped");
        }

        const double tLoop0 = Now();
        if (tLoop0 - monitorCheckT > 2.0) { vb.Find(sc->hwnd); monitorCheckT = tLoop0; }   // window moved?
        bool vblank = false;
        const bool qa = s.queueAhead && s.pacing;
        if (!qa) { qaPrimed = false; qaSkipWait = false; qaSkipNext = false; }
        const bool pairIter = pairNext;      // the refresh queued behind the lit one: drawn now, no vblank wait, no tick
        pairNext = false;
        const bool primeIter = qaSkipWait || pairIter;
        qaSkipWait = false;
        auto tickAt = [&](uint64_t pres, double tt) {
            sc->strobeFrames.store(s.frames);
            g_vkSleepGrid.store(s.sleepGrid);
            g_vkOwnLimit.store(s.reflexOwn);
            sc->tickSlot.store((int)((pres - phaseShift) % (uint64_t)s.frames));
            sc->tickT.store(tt);
            sc->ticks.fetch_add(1);
            sc->tickCv.notify_all();
        };
        if (s.pacing && !primeIter)
        {
            vblank = vb.Wait();
            if (vblank && pairVbT > 0.0)
            {
                // After a pair two refreshes are queued: this is the vblank the queued one would have been drawn at, and
                // the next lit refresh is drawn one vblank later (as DX).
                const double perP = 1.0 / (vb.modeHz > 1.0 ? vb.modeHz : 120.0);
                const double tw = Now();
                if (tw < pairVbT + 1.5 * perP)
                {
                    tickAt(presents - 1, tw);
                    vb.Wait();
                }
                else
                {
                    tickAt(presents - 1, tw - perP);
                    // The queued present waited for a flip: one more vblank empties the queue (at most once in 0.5 s).
                    if (pairWaited && tw - pairDrainT >= 0.5)
                    {
                        tickAt(presents, tw);
                        vb.Wait();
                        pairDrainT = Now();
                        if (++pairDrains <= 20)
                            LOGI("BFI Presenter: QueueDarkRefresh: a flip was still pending after the pair -- skipped one vblank "
                                 "to empty the queue (%d so far)", pairDrains);
                    }
                }
                pairVbT = 0.0;
            }
        }
        // Release the game's frame cap at the vblank itself, not after this
        // refresh's present: the present's varying length shifted each release
        // and games timed their animation to the uneven gaps (DX12 add-on v0.67).
        if (vblank) tickAt(presents, Now());
        const double tVb = Now();
        {
            // Just-in-time release: Half / Quarter cap (any pacing) when the
            // cap interval is a whole number of strobe cycles, or the Refresh
            // cap with Lowest latency + Later release. Needs vblank ticks.
            const int per = std::max(1, CapPeriod(s.gameCap, s.frames, s.capDivisor));
            const bool capOk = s.capJit && per >= 2 && s.frames >= 2 && per % s.frames == 0;
            const bool llOk  = s.laterRelease && s.pacingMode == 1 && per == 1 && s.gameCap >= 1 && s.gameCap != 6 && g_vkSleepLimitUs.load() == 0;
            const double hz = vb.modeHz > 0.0 ? vb.modeHz : 120.0;
            sc->period.store(1.0 / hz);
            sc->lrWindow.store(per / hz);
            sc->lrBaseMs.store(s.laterReleaseMs);
            if (!primeIter) sc->lrAllowed.store((capOk || llOk) && vblank && !sc->fsCtl.load());
        }
        if (qa && qaSkipNext && vblank)
        {
            // The queue is deeper than one extra refresh: let this vblank take
            // a queued refresh without adding one.
            qaSkipNext = false;
            secQaSkips++;
            lastT = Now();
            continue;
        }
        // The frame this cycle should show (1 or 2 after the last one, from the
        // recent average) sometimes finishes a moment after the pick: the
        // refresh then repeats a frame and the next jumps two. If that frame
        // is already submitted, give it up to 3 ms (DX12 add-on v0.66).
        if (((presents - phaseShift) % (uint64_t)s.frames) == 0 && lastShownId)
        {
            const int step = (int)std::floor(llStep + 0.5);
            const uint64_t want = lastShownId + (uint64_t)std::max(step, 1);
            const double w0 = Now();
            while (step >= 1 && Now() - w0 < 0.003)
            {
                bool pending = false;
                {
                    std::lock_guard<std::mutex> l(sc->lock);
                    for (uint32_t i = 0; i < kStage; i++)
                        if (sc->stageId[i] == want && sc->copySubmitted[i] && !sc->copyDone[i])
                        {
                            if (d->GetFenceStatus(dev, sc->copyFence[i]) == VK_SUCCESS) sc->copyDone[i] = true;
                            else pending = true;
                        }
                }
                if (!pending) break;
                SleepShort(0.0002);
            }
        }

        // Which game frame this refresh shows: the same rules as the D3D12
        // presenter (a new frame only at the start of each strobe cycle;
        // Smooth = oldest unseen, one in reserve; Lowest latency = newest).
        const uint32_t slotNow = (uint32_t)((presents - phaseShift) % (uint64_t)s.frames);
        int pick = -1, pickNew2 = -1;       // pickNew2: split comparison's side without BFI (the newest frame)
        uint64_t pickId = 0;
        double pickTime = 0.0;
        bool pickNewG = false;
        double pickRelG = 0.0, pickReadyMs = -1.0;
        uint64_t pickPresentId = 0;
        {
            std::lock_guard<std::mutex> l(sc->lock);
            for (uint32_t i = 0; i < kStage; i++)
                if (sc->stageId[i] && sc->copySubmitted[i] && !sc->copyDone[i] &&
                    d->GetFenceStatus(dev, sc->copyFence[i]) == VK_SUCCESS)
                    sc->copyDone[i] = true;
            int newest = -1, oldestNew = -1, unseen = 0;
            uint64_t newestId = 0, oldestNewId = ~0ull;
            for (uint32_t i = 0; i < kStage; i++)
            {
                if (sc->stageId[i] == 0 || !sc->copyDone[i]) continue;
                if (sc->stageId[i] > newestId) { newest = (int)i; newestId = sc->stageId[i]; }
                if (sc->stageId[i] > lastShownId)
                {
                    unseen++;
                    if (sc->stageId[i] < oldestNewId) { oldestNew = (int)i; oldestNewId = sc->stageId[i]; }
                }
            }
            const bool cycleStart = (slotNow == 0) || lastShown < 0;
            bool ipPicked = false;
            {
                const int fgNow = std::max(1, g_vkFgFactor.load());
                const bool ipAllowed = s.warpInterp && s.frameWarp && R.warp.ok && s.warpGame && fgNow <= 1 && !copyMode;
                g_status.ipCan = ipAllowed ? 1 : 0;
                g_status.ipNow = !s.warpInterp ? 0 : fgNow > 1 ? -1 : (!s.warpGame || gvk::State() <= 0) ? -2 :
                                 !ipOn ? 0 : (s.warpInterp == 2 || (s.warpInterp == 3 && ipEven)) ? 2 : 1;
                if (ipOn && !ipAllowed) { ipOn = false; ipCycle = false; }
                if (cycleStart && ipAllowed)
                {
                    // Learned (LearnPerGame): settled on even pacing in an earlier session -- Automatic starts on it. Even pacing kept
                    // (learned or from the third switch) is let go after 2 minutes at 0.95 or more, and then forgotten for the game.
                    if (s.warpInterp == 3 && !ipLearnChecked && s.learnPerGame && learnGen != 0)
                    {
                        ipLearnChecked = true;
                        if (learnRead.ipEven)
                        {
                            ipEvenStick = ipLearnedEven = true; ipStickHiT = Now();
                            if (ipOn) { ipEven = true; ipEvenT = Now(); }
                            LOGI("BFI Presenter: frame interpolation: Automatic on even pacing from the start (it settled there for this game in an earlier session)");
                        }
                    }
                    if (ipEvenStick)
                    {
                        if (ipOn && ipRateSlow < 0.95) ipStickHiT = Now();
                        else if (Now() - ipStickHiT >= 120.0)
                        {
                            ipEvenStick = false; ipToEven = 0;
                            LOGI("BFI Presenter: frame interpolation: the game held its rate for 2 minutes -- Automatic chooses again%s", ipLearnedEven ? " (no longer remembered for this game)" : "");
                            if (ipLearnedEven && s.learnPerGame) g_learnIpEven = 0;
                            ipLearnedEven = false;
                        }
                    }
                    if (!ipOn && lastShownId && unseen == 0 && newestId == lastShownId)
                    {
                        ipOn = true; ipP = (double)lastShownId; ipRate = 0.9; ipRateSlow = 0.95; ipTwoBehind = 0;
                        ipNewestSeen = newestId; ipFullT = ipEvenT = Now(); ipEven = false; ipEnters++;
                        ipLeaving = false; ipBackT = Now(); ipD = 0.0; ipLagN = 0;
                        if (ipEvenStick && s.warpInterp == 3) ipEven = true;
                        if (ipExitT > 0.0 && Now() - ipExitT < 30.0 && ipExitNeed < 60.0)
                        {
                            ipExitNeed = std::min(60.0, ipExitNeed * 2.0);
                            LOGI("BFI Presenter: frame interpolation: needed again %.0f s after leaving -- now leaves after %.0f s at the strobe rate", Now() - ipExitT, ipExitNeed);
                        }
                        if (ipEnters <= 20) LOGI("BFI Presenter: frame interpolation: a frame missing -- one frame behind, gaps drawn between two frames");
                    }
                    else if (ipOn)
                    {
                        const double got = newestId > ipNewestSeen ? (double)(newestId - ipNewestSeen) : 0.0;
                        if (newestId > ipNewestSeen) ipNewestSeen = newestId;
                        ipRate = 0.9 * ipRate + 0.1 * std::min(got, 3.0);
                        ipRateSlow = 0.995 * ipRateSlow + 0.005 * std::min(got, 3.0);
                        if (s.warpInterp == 3 && !ipLeaving && Now() - ipEvenT >= 5.0)
                        {
                            if (!ipEven)
                            {
                                if (ipRateSlow < 0.88)
                                {
                                    ipEven = true; ipEvenT = ipBackT = Now(); ipToEven++; ipD = 0.0; ipLagN = 0;
                                    if (ipToEven <= 20) LOGI("BFI Presenter: frame interpolation: even pacing (%.2f game frames per strobe cycle)", ipRateSlow);
                                    if (ipToEven == 3)
                                    {
                                        ipEvenStick = true; ipStickHiT = Now();
                                        if (s.learnPerGame && !ipLearnedEven) { g_learnIpEven = 1; ipLearnedEven = true; }
                                        LOGI("BFI Presenter: frame interpolation: even pacing from here on (the game's rate kept moving around the switch point)%s", s.learnPerGame ? " -- remembered for this game" : "");
                                    }
                                }
                            }
                            else if (!ipEvenStick)
                            {
                                if (ipRateSlow < 0.95) ipBackT = Now();
                                else if (Now() - ipBackT >= 10.0) { ipLeaving = true; ipLeaveT = Now(); }
                            }
                        }
                        if (s.warpInterp == 2 || (s.warpInterp == 3 && ipEven))
                        {
                            const double was = ipP;
                            if (s.warpInterpTime)
                            {
                                // by time: the newest frame's age at this cycle is how far behind the picture must be for
                                // the next frame to be there in time
                                const double tn = Now();
                                double tsNew = -1.0;
                                for (uint32_t i = 0; i < kStage; i++)
                                    if (sc->copyDone[i] && sc->stageId[i] == newestId) tsNew = sc->stageTime[i];
                                if (tsNew > 0.0)
                                {
                                    ipLagHist[ipLagAt] = tn - tsNew; ipLagAt = (ipLagAt + 1) % 120; if (ipLagN < 120) ipLagN++;
                                }
                                // t6: the 95th percentile of the last 2 s, not the largest (one hitch of 120 ms held the
                                // delay near 90 ms for 8 s, and running it back down sped the picture up); the delay moves
                                // at most 0.15 ms a cycle (under 1% of speed) unless frames are waited for, and after a
                                // hitch it jumps back to the target in one step instead of drifting there
                                double srt[120]; int ns = 0;
                                for (int i = 0; i < ipLagN; i++) srt[ns++] = ipLagHist[i];
                                std::sort(srt, srt + ns);
                                const double lagP = ns ? srt[std::min(ns - 1, (int)(0.95 * ns))] : 0.0;
                                const double target = std::min(0.1, lagP + 0.001);
                                const bool waiting = tsNew > 0.0 && tn - ipD > tsNew;   // the picture would be past the newest frame
                                if (ipD <= 0.0) { ipD = target; ipT = tn - ipD; }
                                else if (ipD > target + 0.03) { ipD = target; ipResyncs++; }   // after a hitch: back in one step
                                else if (waiting) ipD += 0.25 * std::max(0.0, (tn - tsNew) - ipD);
                                else ipD += std::max(-0.00015, std::min(0.00015, target - ipD));
                                const double T = std::max(ipT, tn - ipD);
                                ipT = T;
                                ipDSum += ipD; ipDN++;
                                // the frames around T
                                int sa2 = -1; uint64_t ia = 0; double ta = 0.0;
                                uint64_t oldId = UINT64_MAX; double oldT = 0.0;
                                for (uint32_t i = 0; i < kStage; i++)
                                {
                                    if (!sc->copyDone[i] || !sc->stageId[i]) continue;
                                    const uint64_t id = sc->stageId[i]; const double ts = sc->stageTime[i];
                                    if (id < oldId) { oldId = id; oldT = ts; }
                                    if (ts <= T && (sa2 < 0 || id > ia)) { sa2 = (int)i; ia = id; ta = ts; }
                                }
                                if (sa2 < 0 && oldId != UINT64_MAX) { ipP = (double)oldId; ipT = oldT; }   // behind everything kept: the oldest
                                else if (sa2 >= 0)
                                {
                                    double tb = -1.0;
                                    for (uint32_t i = 0; i < kStage; i++)
                                        if (sc->copyDone[i] && sc->stageId[i] == ia + 1) tb = sc->stageTime[i];
                                    if (tb > ta)
                                    {
                                        ipP = (double)ia + std::min(1.0, std::max(0.0, (T - ta) / (tb - ta)));
                                        ipGapSum += tb - ta; ipGapN++; ipGapMax = std::max(ipGapMax, tb - ta);
                                    }
                                    else { ipP = (double)ia; if (ia == newestId) ipStalls++; }   // past the newest frame: it waits there
                                }
                                ipP = std::max(ipP, std::min(was, (double)newestId));   // never back to an older picture
                            }
                            else
                            {
                                ipP += ipRate;
                                ipP += 0.15 * ((double)newestId - 1.0 - ipP);
                                ipP = std::max((double)newestId - 3.0, std::min((double)newestId, ipP));
                                ipP = std::max(ipP, std::min(was, (double)newestId));
                            }
                            if (ipLeaving && (std::floor(ipP + 1e-6) > std::floor(was + 1e-6) || Now() - ipLeaveT > 1.0))
                            {
                                ipP = Now() - ipLeaveT > 1.0 ? std::floor(ipP + 0.5) : std::floor(ipP + 1e-6);   // on the frame just reached
                                ipEven = false; ipLeaving = false; ipEvenT = Now();
                                if (ipToEven <= 20) LOGI("BFI Presenter: frame interpolation: only the missing frames (%.2f game frames per strobe cycle for 10 s)", ipRateSlow);
                            }
                        }
                        else
                        {
                            const uint64_t base = (uint64_t)std::floor(ipP + 1e-6);
                            const bool half = ipP - std::floor(ipP + 1e-6) > 0.25;
                            const uint64_t next = base + 1;
                            ipTwoBehind = newestId >= next + 2 ? ipTwoBehind + 1 : 0;
                            if (newestId >= next + 3 || ipTwoBehind >= 3) { ipP = (double)(newestId - 1); ipTwoBehind = 0; }
                            else if (newestId >= next + 1) ipP = (double)next;
                            else if (newestId == next) ipP = half ? (double)next : (double)base + 0.5;
                        }
                        if (ipRate < 0.985) ipFullT = Now();
                        else if (Now() - ipFullT > ipExitNeed)
                        {
                            ipOn = false; ipCycle = false; ipLeaving = false; ipExitT = Now();
                            if (ipEnters <= 20) LOGI("BFI Presenter: frame interpolation: the strobe rate held for %.0f s -- the newest frame again (one frame skipped)", ipExitNeed);
                        }
                    }
                }
                if (ipOn && cycleStart)
                {
                    ipCycle = false;
                    const uint64_t a = (uint64_t)std::floor(ipP);
                    const float f = (float)(ipP - std::floor(ipP));
                    int sa = -1, sb = -1;
                    for (uint32_t i = 0; i < kStage; i++)
                    {
                        if (!sc->copyDone[i]) continue;
                        if (sc->stageId[i] == a) sa = (int)i;
                        if (sc->stageId[i] == a + 1) sb = (int)i;
                    }
                    if (sa < 0) ipOn = false;
                    else if (f < 1.0f / 32.0f || f > 31.0f / 32.0f || sb < 0)
                    { pick = (f > 31.0f / 32.0f && sb >= 0) ? sb : sa; ipPicked = true; ipAsIs++; }
                    else { pick = sb; ipPicked = true; ipCycle = true; ipA = a; ipSlotA = sa; ipF = f; ipCycles++; secIpBetween++; }
                }
                else if (ipOn && !cycleStart && lastShown >= 0 && sc->stageId[lastShown] == lastShownId && sc->copyDone[lastShown])
                { pick = lastShown; ipPicked = true; }
                if (ipOn && Now() - ipLogT >= 10.0)
                {
                    if (ipLogT > 0.0)
                        LOGI("BFI Presenter: frame interpolation: last 10 s, %d strobe cycles drawn between two frames, %d on a frame as rendered "
                             "(game frames per strobe cycle %.2f)", ipCycles, ipAsIs, ipRate);
                    if (ipLogT > 0.0 && ipDN > 0)
                        LOGI("BFI Presenter: frame interpolation by time: %.1f ms behind on average, game frames %.1f ms apart (%.1f at most), "
                             "%d cycles waited at the newest frame, %d jumps back after a hitch", ipDSum / ipDN * 1000.0, ipGapN ? ipGapSum / ipGapN * 1000.0 : 0.0,
                             ipGapMax * 1000.0, ipStalls, ipResyncs);
                    ipDSum = ipGapSum = ipGapMax = 0.0; ipDN = ipGapN = ipStalls = ipResyncs = 0;
                    ipLogT = Now(); ipCycles = ipAsIs = 0;
                }
            }
            if (ipPicked) {}
            else if (!cycleStart && lastShown >= 0 && sc->stageId[lastShown] == lastShownId && sc->copyDone[lastShown])
                pick = lastShown;
            else if (s.pacingMode == 0 && oldestNew >= 0)
            {
                pick = oldestNew;
                if (cycleStart) extraCycles = (unseen >= 2) ? extraCycles + 1 : 0;
                if (s.smoothCatchUp && unseen <= 2 && extraCycles >= 3 && newest >= 0)
                {
                    // Two frames waiting for 3 cycles in a row is standing
                    // latency: show the newer one (DX12 add-on v0.70; picking
                    // "the newest but one" kept Smooth a full cycle behind).
                    pick = newest;
                    extraCycles = 0;
                }
                else if (unseen > 2)
                {
                    uint64_t bestId = 0;
                    for (uint32_t i = 0; i < kStage; i++)
                        if (sc->stageId[i] > lastShownId && sc->stageId[i] < newestId && sc->copyDone[i] && sc->stageId[i] > bestId)
                        { pick = (int)i; bestId = sc->stageId[i]; }
                    extraCycles = 0;
                }
            }
            else if (newest >= 0)
                pick = (s.pacingMode == 0 && lastShown >= 0 && sc->stageId[lastShown] == lastShownId) ? lastShown : newest;
            if (pick >= 0)
            {
                pickId = sc->stageId[pick];
                pickTime = sc->stageTime[pick];
                // A new frame at the lit pick: when it was released, and how long it was ready (copy done) before now.
                pickNewG = cycleStart && pickId != lastShownId;
                pickRelG = (pickNewG && sc->gRelId[pickId % kLr] == pickId) ? sc->gRelT[pickId % kLr] : 0.0;
                pickReadyMs = pickNewG ? (sc->gDoneId[pickId % kLr] == pickId ? (Now() - sc->gDoneT[pickId % kLr]) * 1000.0 : 0.0) : -1.0;
                pickPresentId = sc->stagePresentId[pick];
                sc->presCurSlot = pick;
                // Split comparison: its side without BFI shows the newest finished game frame at every refresh, like a
                // display without BFI (120 fps at 120 Hz: every frame), while the BFI side keeps one frame per strobe cycle.
                pickNew2 = (s.split && newest >= 0 && newestId > pickId) ? newest : pick;
                sc->presCurSlot2 = pickNew2 != pick ? pickNew2 : -1;
                if (cycleStart)
                {
                    if (pickId == lastShownId) secFrameRepeats++;
                    else if (lastShownId && pickId > lastShownId + 1) secFrameSkips += (int)(pickId - lastShownId - 1);
                    {
                        const double p = ipOn ? ipP : (double)pickId;
                        cycPicRep = (pickId == lastShownId && std::fabs(p - picShownP) < 1e-6) ? 1 : 0;
                        secPicRepeats += cycPicRep;
                        picShownP = p;
                    }
                    if (lastShownId && pickId >= lastShownId)
                    {
                        const int step = (int)(pickId - lastShownId);
                        if (CapPeriod(s.gameCap, s.frames, s.capDivisor) > s.frames) { if (step >= 2) secSkipU++; }   // frame lit over several cycles: 0/1 steps are normal
                        else
                        {
                            const int expect = std::max(1, (int)std::floor(llStep + 0.5));
                            if (step < expect) secRepU++;
                            else if (step > expect) secSkipU++;
                        }
                    }
                    if (lastShownId && pickId > lastShownId)
                    {
                        const double dd = (double)(pickId - lastShownId);
                        llStep = llStep > 0.0 ? 0.95 * llStep + 0.05 * std::min(dd, 8.0) : dd;
                    }
                }
            }
            // Frame warp keeps the frame shown before this one in the ring: what is the same in both stands still on
            // the screen (a HUD) and is not moved.
            cycleStartW = cycleStart;
            if (cycleStart && !ipOn) ipCycle = false;          // (Halfway sets it below, for this cycle)
            if (cycleStart) cycRepeatW = lastShownId && pickId == lastShownId;
            if (!s.frameWarp || !R.warp.ok) { warpPrev = -1; warpPrevId = 0; }
            else if (pick >= 0 && lastShown >= 0 && lastShownId && pickId != lastShownId)
            {
                warpPrev = (pick != lastShown && sc->stageId[lastShown] == lastShownId) ? lastShown : -1;
                warpPrevId = warpPrev >= 0 ? lastShownId : 0;
            }
            if (ipCycle && ipSlotA >= 0 && sc->stageId[ipSlotA] == ipA) { warpPrev = ipSlotA; warpPrevId = ipA; }   // interpolation: the frame before
            sc->presPrevSlot = warpPrev;
            warpPrevReady = warpPrev >= 0 && warpPrev != pick && sc->stageId[warpPrev] == warpPrevId && sc->copyDone[warpPrev];
        }
        if (pick < 0)
        {
            if (!vblank) SleepSec(0.001);
            continue;                                      // nothing to show yet
        }

        Constants c = {};
        c.outType = (uint32_t)ResolveOutput(s, sc);
        if ((int)c.outType != lastOutType)
        {
            LOGI("BFI Presenter: output %s (%s, format %d, colour space %d)", OutName((int)c.outType),
                 s.output >= 0 ? "set in the settings" : "Auto", (int)sc->format, (int)sc->colorSpace);
            lastOutType = (int)c.outType;
        }
        c.frames = (uint32_t)s.frames;
        c.slot   = slotNow;
        c.method = (!s.enabled || copyMode) ? 2u : hitchPaused ? 3u : (uint32_t)s.method;
        c.soften = (c.method < 2u) ? soften : 0.0f;   // LCD phase swap fade
        c.splitMode = s.split ? (s.splitSide ? 2u : 1u) : 0u;
        c.splitX    = s.split ? (float)sc->extent.width * (float)s.splitPos / 100.0f : 0.0f;
        c.splitSeam = s.split ? (float)s.splitSeam : 0.0f;

        // ABL guard (HDR): read the last measurement once its draw is done and
        // find the highest lit-refresh ceiling whose screen average stays
        // within the panel budget (see the D3D12 presenter, v0.52/v0.53).
        if (measSub && R.measPtr && sc->presDoneSub.load() >= measSub)
        {
            static float cells[32 * 18];
            for (int i = 0; i < 32 * 18; i++) cells[i] = std::max(R.measPtr[i], 0.0f) * 80.0f;
            {
                double a = 0.0;   // rows 18-35: the APL Limiter's cells
                for (int i = 32 * 18; i < 32 * 36; i++) a += std::max(0.0f, std::min(1.0f, R.measPtr[i]));
                aplNow = a / (32.0 * 18.0);
            }
            auto avgAt = [&](double C) { return AblAvgAt(cells, C, false, s.frames, s.method == 1); };
            const double peak = s.peakNits;
            const AblCurveT curve = AblMakeCurve(s.ablCurve, peak, (double)s.ablBudget);
            auto loadAt = [&](double C) { return AblLoadAt(cells, C, curve); };
            if (loadAt(peak) <= 1.0) ablSolve = peak;
            else
            {
                double lo = 50.0, hi = peak;
                for (int it = 0; it < 24; it++)
                {
                    const double mid = 0.5 * (lo + hi);
                    if (loadAt(mid) <= 1.0) lo = mid; else hi = mid;
                }
                ablSolve = lo;
            }
            litAvg = avgAt(ablSolve);
            rawAvg = avgAt(1.0e9);
            measSub = 0;
        }
        const bool ablOn = s.ablGuard && R.psoMeas && s.enabled && c.outType != 0 && c.outType != 3;   // HDR outputs (1, 2, 4, 5)
        ceilTarget = (ablOn && ablSolve > 0.0) ? std::min(ablSolve, (double)s.peakNits) : (double)s.peakNits;
        {
            const double nowT = Now(), dt = std::min(nowT - ablT, 0.1);
            ablT = nowT;
            if (ceilNow < 0.0 || !ablOn) ceilNow = ceilTarget;
            else if (ceilTarget < ceilNow - 5.0)
            {
                ablLowT = nowT;
                ceilNow += (ceilTarget - ceilNow) * (1.0 - std::exp(-dt / 0.08));
            }
            else if (nowT - ablLowT > 1.5)
                ceilNow += (ceilTarget - ceilNow) * (1.0 - std::exp(-dt / 2.5));
        }
        c.gain    = s.gain;
        c.dfloor  = s.dfloor;
        c.knee    = s.knee;
        c.ceilLin = (c.outType == 0 || c.outType == 3) ? 1.0f : (float)(std::floor(ceilNow / 10.0 + 0.5) * 10.0 / 80.0);
        c.flags   = (s.rolloff ? 1u : 0u) | (s.sine ? 2u : 0u) | (s.invert ? 4u : 0u) | (s.rolling ? 8u : 0u) |
                    (c.outType >= 4 ? (s.sdrGamma == 1 ? 32u : s.sdrGamma == 2 ? 64u : 0u) | (s.sdrMethod == 1 ? 128u : 0u) | (s.sdrMethod == 2 ? 256u : 0u) |
                                             (s.sdrMethod == 2 && s.sdrBoostSpace ? 512u : 0u) : 0u) |
                    (s.ablColor ? 8388608u : 0u);
        if (GradualSaverOn(s))
        {
            c.flags |= 16u;
            c.phase = (float)(std::floor(gradPhase * 256.0) / 256.0);   // steps of 1/256 refresh: buffers can still be reused
        }
        c.seam    = s.rollSeam;
        c.decay   = s.rollDecay;
        c.sdrScale = s.sdrWhite / 80.0f;
        {
            // knee given as signal level (what the game writes); the shader works in linear light
            const float k = s.sdrKnee;
            c.sdrKnee = s.sdrGamma == 1 ? std::pow(k, 2.2f) : s.sdrGamma == 2 ? std::pow(k, 2.4f)
                                         : (k <= 0.04045f ? k / 12.92f : std::pow((k + 0.055f) / 1.055f, 2.4f));
            if (s.sdrMethod == 2) c.sdrKnee = s.sdrBoostStart;   // RenoFX: Start, already linear
            c.rfxRamp = s.sdrBoostRamp;
            c.rfxColor = s.sdrBoostColor / 100.0f;
            c.gamut = c.outType >= 4 ? s.sdrGamut : 0.0f;
            const float hi = std::min(s.sdrHiNits, s.peakNits);
            c.sdrPeak = hi > s.sdrWhite ? hi / 80.0f : 0.0f;
            // RenoFX's APL Limiter: from a scene average of 30% of SDR white the boost fades out smoothly, and is gone
            // for an all-white screen (its HDR_BOOST_APL_START 30, minimum 0), from the frame being shown.
            // The shader takes the average from the frame itself (apl.comp before the BFI pass); aplNow, read back
            // a frame or two later, is only for the overlay.
            aplOn = R.psoA && c.outType >= 4 && s.sdrMethod == 2 && s.sdrBoostApl && c.sdrPeak > c.sdrScale;
            c.rfxApl = aplOn ? 1.0f : 0.0f;
            lastAplCut = 0.0f;
            if (aplOn && aplNow >= 0.0)
            {
                const double x = std::max(0.0, std::min(1.0, (aplNow - 0.30) / 0.70));
                lastAplCut = (float)(x * x * (3.0 - 2.0 * x));
            }
            if (!aplOn) { aplNow = -1.0; aplFrameId = ~0ull; }
        }

        // real image
        VkSemaphore acqSem = R.acq[acqIdx];
        acqIdx = (acqIdx + 1) % (sc->nReal + 1);
        uint32_t idx = 0;
        {
            const int fsNow = sc->fse ? (sc->fseHeld ? 1 : 0) : -1;
            if (fsNow != fseShown) { fseShown = fsNow; std::lock_guard<std::mutex> l(g_cfgLock); g_status.fseState = fsNow; }
        }
        if (sc->fse && !sc->fseHeld && Now() - fseRetryT > 0.5)
        {
            fseRetryT = Now();
            const VkResult fr = d->AcquireFullScreenExclusiveModeEXT(dev, sc->real);
            if (fr == VK_SUCCESS) { sc->fseHeld = true; LOGI("BFI Presenter: exclusive fullscreen acquired"); }
        }
        VkResult ar = d->AcquireNextImageKHR(dev, sc->real, 100000000ull, acqSem, VK_NULL_HANDLE, &idx);
        const double tAcq = Now();
        if (ar == VK_TIMEOUT || ar == VK_NOT_READY) continue;
        if (ar == VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT)
        {
            if (sc->fseHeld) LOGI("BFI Presenter: exclusive fullscreen lost (alt-tab?) -- reacquired when possible");
            sc->fseHeld = false;
            acqIdx = (acqIdx + sc->nReal) % (sc->nReal + 1);   // the semaphore was not used
            SleepShort(0.005);
            continue;
        }
        if (ar == VK_SUBOPTIMAL_KHR) sc->suboptimal.store(true);
        else if (ar != VK_SUCCESS)
        {
            LOGW("BFI Presenter: real swap chain acquire returned %d -- the game will be asked to recreate it", (int)ar);
            sc->status.store((int)ar);
            break;
        }

        // Frame warp: how far ahead of its frame this strobe cycle shows it, decided once per cycle (the lit and dark
        // refreshes show the same picture), as the share of the motion measured from the frame shown before, in 1/256.
        if (!s.frameWarp || !R.warp.ok)
        {
            if (warpClock.lastId) { warpClock.Reset(); R.warp.Forget(); }
            warpAhead = 0.0; half.back = 0.0;
        }
        else if (cycleStartW)
        {
            const bool halfOn = s.warpHalf && !s.warpInterp && !ipOn && !copyMode && s.warpGame && std::max(1, g_vkFgFactor.load()) <= 1 && gvk::State() > 0;
            warpClock.low = halfOn && half.back > 0.45 ? -0.1 : 0.0;
            warpAhead = warpClock.Cycle(((s.warpEven || halfOn) && s.warpGame && gvk::State() > 0 && (std::max(1, g_vkFgFactor.load()) <= 1 || s.warpGameFg)) ? 2 : 1,
                                        pickId, pickTime, Now(), (double)s.frames * sc->period.load(),
                                        halfOn ? 1.0 : s.gameCap == 6 ? std::max((double)s.warpMax, WarpEvenNeed(s.capFps * s.frames * sc->period.load())) : (double)s.warpMax,
                                        // 1.0.74 (as DX): at the frame rate cap Only from gives way to the rate set
                                        s.gameCap == 6 ? std::min((double)s.warpMinRate / 100.0 * (s.enabled ? 1.0 : 0.5), s.capFpsAuto ? WarpAutoFloor(halfOn) * (s.enabled ? 1.0 : 0.5) : 0.9 * s.capFps * s.frames * sc->period.load())
                                                       // 1.0.76: with BFI off every refresh is a cycle (120 a second), so Only from
                                                       // is taken against half of them, as with BFI on -- 75% of 120 asked for 90 fps,
                                                       // and Oblivion at 38 fps (32%) flipped on and off around a lowered 30%
                                                       : (double)s.warpMinRate / 100.0 * (s.enabled ? 1.0 : 0.5));
            if (halfOn || half.back > 0.0)
            {
                warpAhead = half.At(halfOn, warpClock.engaged, warpClock.rate, warpAhead);
                if (warpAhead < 0.0 && !ipOn)
                {
                    // before the newest frame: drawn between it and the one before it, which may never have been shown
                    if (warpPrevId + 1 != pickId)
                        for (uint32_t i = 0; i < kStage; i++)
                            if (sc->stageId[i] && sc->stageId[i] + 1 == pickId && sc->copyDone[i]) { warpPrev = (int)i; warpPrevId = sc->stageId[i]; sc->presPrevSlot = warpPrev; }
                    if (warpPrev >= 0 && warpPrev != pick && warpPrevId + 1 == pickId && sc->stageId[warpPrev] == warpPrevId && sc->copyDone[warpPrev])
                    { ipCycle = true; ipA = warpPrevId; ipSlotA = warpPrev; ipF = (float)(1.0 + warpAhead); secIpBetween++; warpPrevReady = true; }
                }
                static bool said = false;
                if (!said && half.back >= 0.5) { said = true; LOGI("BFI Presenter: frame warp, Halfway: every flash half a game frame later -- drawn between two frames, or moved half a frame at most (%.2f game frames per strobe cycle)", warpClock.rate); }
            }
        }
        uint64_t warpOld = 0;
        c.warp = 0.0f; c.warpSrc = 0; c.warpPrevN = 0.0f; c.warpLag = 0.0f;
        c.warpSnapX = s.warpSnapX; c.warpSnapY = s.warpSnapY;
        if (s.warpEdge == 0) c.flags |= 8192u; else if (s.warpEdge == 1) c.flags |= 4096u;   // the screen edges (FrameWarpEdge)
        // what stands still, found in the frames from before ReShade's effects (FrameWarpStillBeforeEffects)
        if (s.warpStillPre && warpPrev >= 0 && sc->pre[pick] && sc->preOk[pick] && sc->preOk[warpPrev])
            c.flags |= 16384u | (sc->preWin[pick] && sc->preWin[warpPrev] ? 16777216u : g_rsOverlayOpen.load() ? 32768u : 0u);   // ReShade's window open: the finished frames too
        if (s.osd && Now() - Osd::drawnT.load() < 0.5)    // the BFI OSD on the frame: never moved (its background is see-through)
        {
            auto px = [](float v) { return (uint32_t)std::max(0.0f, std::min(65535.0f, v)); };
            c.osdA = px(Osd::drawnRect[0]) | px(Osd::drawnRect[1]) << 16;
            c.osdB = px(Osd::drawnRect[2]) | px(Osd::drawnRect[3]) << 16;
        }
        bool ipDrawn = false;
        if (ipCycle && warpPrevReady && warpPrevId == ipA && pickId == ipA + 1 && sc->gSlotId[pick] == pickId && pickId != 0)
        {
            // Interpolated (as DX): the frame picked (ipA + 1) moved back by (1 - ipF) of its motion; what it hides there is
            // taken from the frame before (flags & 65536)
            ipDrawn = true;
            c.warp = -(float)(std::floor((1.0 - (double)ipF) * 256.0 + 0.5) / 256.0);
            c.warpPrevN = 1.0f; c.warpSrc = sc->gSlotDepth[pick] ? 1u : 2u; c.warpLag = 0.0f;
            if (s.warpLayerDebug && s.hudCapture) c.flags |= 4194304u;   // 1.0.60: what the HUD capture holds, tinted
            c.warpSnapX = 0.0f; c.warpSnapY = 0.0f;
            c.flags |= 65536u;
            const uint64_t cut = sc->gCutId;
            if ((cut && pickId >= cut && pickId < cut + 3) || (s.warpPauseLb && gvk::Letterboxed()))
            { c.warp = 0.0f; c.warpSrc = 0; c.flags &= ~65536u; }
        }
        if (ipDrawn) {}
        else if (warpAhead > 0.0 && !ipOn && s.frameWarp && R.warp.ok && !copyMode && (warpOld = R.warp.PairFor(pickId, pickTime)) != 0 &&
            warpPrevReady && warpPrevId == warpOld)
        {
            // The game's own motion (where it hands DLSS its motion vectors and depth, gvk): one game frame's motion,
            // warpAhead frames on. Otherwise the motion measured between this frame and the one shown before.
            const int fgF = std::max(1, g_vkFgFactor.load());
            const bool gOk = s.warpGame && (fgF <= 1 || s.warpGameFg) && sc->gSlotId[pick] == pickId && pickId != 0;
            if (gOk)
            {
                const double ahead = fgF > 1 ? std::min(warpAhead, (double)s.warpMaxGameFg) : warpAhead;
                c.warp = (float)(std::floor(ahead * 256.0 + 0.5) / 256.0);
                c.warpPrevN = (float)(pickId - warpOld);
                c.warpSrc = sc->gSlotDepth[pick] ? 1u : 2u;
                c.warpLag = fgF > 1 ? sc->gSlotLag[pick] : 0.0f;
                if (s.warpLayerDebug && s.hudCapture) c.flags |= 4194304u;   // 1.0.60: what the HUD capture holds, tinted (FrameWarpHudLayerDebug)
                if (s.warpEase && (fgF > 1 || s.warpEaseNoFg) && s.warpEaseStr > 0.001f)
                    c.flags |= 2048u | ((uint32_t)std::min(255.0f, s.warpEaseStr * 64.0f + 0.5f) << 24);   // moves past the rendered frame ease off (without frame generation: FrameWarpGameMotionEaseNoFG)
            }
            // Even pacing is for the game's motion only: a frame that arrived in time isn't moved by the measured motion.
            else if (s.warpEven && warpClock.repeats == 0) c.warp = 0.0f;
            else c.warp = (float)(std::floor(warpAhead / (double)(pickId - warpOld) * 256.0 + 0.5) / 256.0);
            // Around a camera cut the game flags: shown as rendered (no motion connects two shots), for 3 rendered frames.
            const uint64_t cut = sc->gCutId;
            if (c.warp != 0.0f && cut && pickId >= cut && pickId < cut + 3 * (uint64_t)fgF)
            {
                c.warp = 0.0f; c.warpSrc = 0;
                if (cycleStartW) secWarpCut++;
            }
            // A cutscene letterboxed through DLSS: shown as rendered (its quick cuts have no motion to follow).
            if (c.warp != 0.0f && s.warpPauseLb && gvk::Letterboxed())
            {
                c.warp = 0.0f; c.warpSrc = 0;
                if (cycleStartW) secWarpLb++;
            }
            // The warp guard: repeats shown as they are while it holds.
            if (c.warp != 0.0f && cycRepeatW && s.warpGuard && Now() < warpRepHoldT)
            {
                c.warp = 0.0f; c.warpSrc = 0;
                if (cycleStartW) secWarpHeld++;
            }
            if (c.warp == 0.0f) c.flags &= ~2048u;
        }
#ifdef _WIN64
        // FrameWarpInputEase (as DX 1.0.64): a filled flash moved less as soon as the sticks and the mouse go still
        if (s.warpInputEase && c.warp > 0.0f && half.back <= 0.0) c.warp = (float)(std::floor(c.warp * cin::EaseFactor(s.warpInputEaseMs) * 256.0 + 0.5) / 256.0);
#endif
        if (s.warpWholePx) c.flags |= 2097152u;   // FrameWarpWholePixels: a moved pixel taken whole
        if (cycleStartW && c.warp != 0.0f) { secWarpCycles++; secWarpSum += warpAhead; secWarpGame += c.warpSrc != 0 ? 1 : 0; }
        if (c.warpSrc != 0 && std::fabs(c.warp) > secDilAhead) secDilAhead = std::fabs(c.warp);
        if (sc->format == VK_FORMAT_R16G16B16A16_SFLOAT) c.flags |= 1024u;   // linear frames (frame warp's comparisons)

        bool dumpNow = false;
        if (pickNew2 < 0) pickNew2 = pick;
        const uint64_t pickId2 = sc->stageId[pickNew2];
        const bool reuse = !(R.dumpPtr && dumpLeft > 0) &&
                           bufValid[idx] && bufFrame[idx] == pickId && bufFrame2[idx] == pickId2 && memcmp(&bufConst[idx], &c, sizeof(c)) == 0;
        VkSemaphore presentWait = acqSem;
        double tFence = Now();
        if (reuse) secReused++;
        else
        {
            const double tFw0 = tFence;
            d->WaitForFences(dev, 1, &R.fence[idx], VK_TRUE, 1000000000ull);
            d->ResetFences(dev, 1, &R.fence[idx]);
            tFence = Now();
            {
                // 1.0.57 (as DX): waited behind GPU work for longer than a refresh
                const double gw = tFence - tFw0;
                if (gw > secGpuWaitMax) secGpuWaitMax = gw;
                if (gw > sc->period.load()) secGpuStalls++;
            }
            VkCommandBuffer cb = R.rt ? R.rtCmd[idx] : R.cmd[idx];
            d->ResetCommandBuffer(cb, 0);
            VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            d->BeginCommandBuffer(cb, &bi);
            if (!copyMode && R.psoA && (!R.aplInit || (aplOn && pickId != aplFrameId)))
            {
                // RenoFX APL Limiter: the frame's average before its first refresh, so its boost uses its own
                // average (as RenoFX does); later refreshes of the frame reuse it.
                const VkPipelineStageFlags rd = R.rt ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT
                                                     : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
                VkImageMemoryBarrier ab = ImgBarrier(R.aplImg, R.aplInit ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED,
                                                     VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT);
                d->CmdPipelineBarrier(cb, rd | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &ab);
                R.aplInit = true;
                if (aplOn && pickId != aplFrameId)
                {
                    d->CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.psoA);
                    d->CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.plA, 0, 1, &R.dsA[pick], 0, nullptr);
                    d->CmdPushConstants(cb, R.plA, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(c), &c);
                    d->CmdDispatch(cb, 1, 1, 1);
                    aplFrameId = pickId;
                }
                ab = ImgBarrier(R.aplImg, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
                d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, rd, 0, 0, nullptr, 0, nullptr, 1, &ab);
            }
            // Frame warp's GPU time: this image's last command buffer is done (its fence was waited above).
            if (R.tsPool)
            {
                if (R.tsPending[idx])
                {
                    uint64_t q[4] = {};
                    if (d->GetQueryPoolResults(dev, R.tsPool, 4 * idx, 4, sizeof(q), q, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
                    {
                        const double passMs = q[1] >= q[0] ? (double)(q[1] - q[0]) * R.tsToMs : -1.0;
                        const double drawMs = q[3] >= q[2] ? (double)(q[3] - q[2]) * R.tsToMs : -1.0;
                        tsPassMs = R.tsPasses[idx] && passMs < 50.0 ? passMs : -1.0;
                        tsDrawMs = drawMs < 50.0 ? drawMs : -1.0;
                        tsDrawWarped = R.tsWarped[idx] ? 1 : 0;
                    }
                    R.tsPending[idx] = false;
                }
                d->CmdResetQueryPool(cb, R.tsPool, 4 * idx, 4);
            }
            if (R.crtTsPool)
            {
                // 1.0.57: the CRT hand-off's passes from this image's last command buffer (done: its fence was waited above),
                // each from the timestamp before it; logged every 10 s (as DX), the total per refresh in the timing log
                if (const uint32_t m = R.crtTsMask[idx])
                {
                    uint64_t q[8] = {};
                    bool okq[8] = {};
                    for (int k = 0; k < 7; k++)
                        if (m & (1u << k))
                            okq[k] = d->GetQueryPoolResults(dev, R.crtTsPool, 8 * idx + k, 1, sizeof(uint64_t), &q[k], sizeof(uint64_t),
                                                            VK_QUERY_RESULT_64_BIT) == VK_SUCCESS;
                    if (okq[0])
                    {
                        int prev = 0;
                        for (int k = 1; k < 7; k++)
                        {
                            if (!okq[k]) continue;
                            const double ms = q[k] >= q[prev] ? (double)(q[k] - q[prev]) * R.tsToMs : -1.0;
                            if (ms >= 0.0 && ms < 50.0) { crtPassSum[k] += ms; crtPassCnt[k]++; }
                            prev = k;
                        }
                        if (okq[6] && q[6] >= q[0]) tsCrtMs = (double)(q[6] - q[0]) * R.tsToMs;
                        crtFramesTimed++;
                    }
                    R.crtTsMask[idx] = 0;
                }
                d->CmdResetQueryPool(cb, R.crtTsPool, 8 * idx, 8);
                if (crtLogT <= 0.0) crtLogT = tLoop0;
                if (tLoop0 - crtLogT >= 10.0)
                {
                    if (crtFramesTimed > 0)
                    {
                        static const char *kNm[7] = { "", "the frame as shown", "pattern", "sharpen", "soften", "grain", "tail" };
                        std::string pl;
                        char one[96];
                        double tot = 0.0;
                        for (int k = 1; k < 7; k++)
                        {
                            if (!crtPassCnt[k]) continue;
                            const double a = crtPassSum[k] / crtPassCnt[k];
                            tot += a * crtPassCnt[k] / crtFramesTimed;
                            snprintf(one, sizeof(one), "%s%s %.3f (%.0f%%)", pl.empty() ? "" : ", ", kNm[k], a, 100.0 * crtPassCnt[k] / crtFramesTimed);
                            pl += one;
                        }
                        LOGI("BFI Presenter: CRT hand-off, its passes per drawn picture, last %.0f s (%d pictures; ms, %% of them): %s; "
                             "together %.3f", tLoop0 - crtLogT, crtFramesTimed, pl.c_str(), tot);
                    }
                    for (int k = 0; k < 8; k++) { crtPassSum[k] = 0.0; crtPassCnt[k] = 0; }
                    crtFramesTimed = 0;
                    crtLogT = tLoop0;
                }
            }
            const bool tsOn = R.tsPool && logf && !copyMode;
            if (tsOn) d->CmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, R.tsPool, 4 * idx + 0);
            bool warpTouched = false;
            if (!copyMode && R.warp.ready)
            {
                R.warp.ToGeneral(d, cb);
                // A frame's first refresh measures its brightness pyramid; the motion from the frame before is measured
                // only when the frame is shown moved, once per pair.
                if (s.frameWarp && R.warp.ok)
                {
                    if (pickId != R.warp.id[R.warp.cur])
                    {
                        R.warp.RecordLuma(d, cb, (uint32_t)pick, pickId, pickTime, (c.flags & 1024u) != 0);
                        warpTouched = true;
                    }
                    if (c.warp != 0.0f && (c.warpSrc == 0 || s.warpMeasFix) && (R.warp.flowNew != pickId || R.warp.flowOld != warpOld))
                    {
                        R.warp.RecordFlow(d, cb, s.warpMatch != 0);
                        if (s.warpMeasFix && c.warpSrc != 0) R.warp.RecordFix(d, cb, (uint32_t)pick);   // 1.0.75 test: where the measured motion replaces the game's
                        warpTouched = true;
                    }
                    if (s.warpVecDebug && s.warpMeasFix && c.warp != 0.0f && c.warpSrc != 0) c.warpSrc |= 512u;
                    if (s.warpMeasFix && c.warp != 0.0f && c.warpSrc != 0) c.warpSrc |= 1024u;   // 1.0.75 test: FrameWarpMeasuredWhereWrong (t8: frame interpolation too)
                    if (s.warpShade && c.warp != 0.0f && (c.warpSrc & 255u) == 1u && warpPrev >= 0)   // 1.0.77 test: FrameWarpKeepShadows
                    {
                        const bool made = R.warp.shadeNew == pickId && R.warp.shadeOld == warpPrevId;
                        if (R.warp.RecordShade(d, cb, (uint32_t)pick, (uint32_t)warpPrev, pickId, warpPrevId, c.warpPrevN, c.outType == 2)) { c.warpSrc |= 8192u; if (!made) warpTouched = true; }
                    }
                    if (s.warpContact && c.warp != 0.0f && (c.warpSrc & 255u) == 1u) c.warpSrc |= 2048u | (s.warpVecDebug ? 4096u : 0u);   // 1.0.76 t26: FrameWarpContactEdges (4096: its debug tint)
                    // frame interpolation (1.0.54 test): the newer frame's motion pushed forward to the moment shown
                    if ((c.flags & 65536u) && c.warp < 0.0f && s.warpInterpSplat && R.warp.ipOk && sc->gSlotDepth[pick])
                    {
                        if (R.warp.RecordSplat(d, cb, (uint32_t)pick, pickId, -c.warp)) { c.flags |= 131072u; warpTouched = true; }
                        if (!g_ipSplatLogged) { g_ipSplatLogged = true; LOGI("BFI Presenter: frame interpolation: the newer frame's motion is pushed forward to the moment shown (FrameWarpInterpolateSplat)"); }
                    }
                    // 1.0.80 (as DX): interpolation from both frames, where both have the game's motion and distance
                    if ((c.flags & 65536u) && c.warp < 0.0f && s.warpInterpBoth && !s.warpInterpSplat && (c.warpSrc & 255u) == 1u && warpPrev >= 0 &&
                        sc->gSlotId[warpPrev] == warpPrevId && sc->gSlotDepth[warpPrev])
                    {
                        bool made = false;
                        if (R.warp.RecordPick(d, cb, (uint32_t)pick, (uint32_t)warpPrev, pickId, warpPrevId, c.warp, (c.flags & 1024u) != 0, c.outType == 2, s.warpContact != 0, &made))
                        {
                            c.warpSrc |= 16384u; if (made) warpTouched = true;
                            static bool said = false;
                            if (!said) { said = true; LOGI("BFI Presenter: frame interpolation: drawn from both frames (FrameWarpInterpolateBoth)"); }
                        }
                    }
                    if ((c.flags & 65536u) && s.warpInterpDebug) c.flags |= 262144u;
                    if (warpTouched) R.warp.ToShade(d, cb);
                }
            }
            // CRT hand-off (1.0.54 test): CRT-Standalone's pattern drawn after frame warp, into the final texture the BFI
            // pass then shows (flags & 524288); with the shader handing off, every picture is drawn here
            // 1.0.58: HDR games too -- the frames as the passes were made for (CRT-Standalone's PIPELINE 0: 8-bit sRGB-encoded,
            // 1: scRGB, 2: HDR10), which crtvk::on_finish also checks against the shader's PIPELINE
            const bool crtFrames = R.crt.pipe == 0 ? ((c.flags & 1024u) == 0 && c.outType != 3 && c.outType != 5)
                                 : R.crt.pipe == 1 ? c.outType == 1 : c.outType == 2;
            if (s.crtHandoff && R.crt.ok && R.rt && !copyMode && crtvk::state.load() == 2 && sc->crtSlotOk[pick].load() &&
                crtFrames && R.warp.ready)
            {
                const int pv = c.warp != 0.0f ? warpPrev : pick;
                R.crt.tsPool = (R.crtTsPool && logf) ? R.crtTsPool : VK_NULL_HANDLE;   // with the timing log, as DX
                R.crt.tsBase = 8 * idx; R.crt.tsMask = 0;
                if (R.crt.Record(d, cb, sc, c, (uint32_t)pick, pickId, pv, idx, R.plC, R.dsC[pick], R.dsN[pickNew2], R.warp.dsW[pick][pv]))
                    c.flags |= 524288u;
                R.crtTsMask[idx] = R.crt.tsMask;
                R.crt.tsPool = VK_NULL_HANDLE;
            }
            if (tsOn) d->CmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, R.tsPool, 4 * idx + 1);
            c.warpSrc |= (uint32_t)std::lround(std::max(0.0f, std::min(8.0f, s.warpZoom)) * 10.0f) << 16;   // 1.0.75: FrameWarpZoom (bits 16-23, every flash)
            VkDescriptorSet warpSet = R.warp.ready ? R.warp.dsW[pick][c.warp != 0.0f ? warpPrev : pick] : VK_NULL_HANDLE;
            if (copyMode)
            {
                VkImageMemoryBarrier br2[2] = {
                    ImgBarrier(sc->realImg[idx], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT),
                    ImgBarrier(sc->stage[pick], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0, VK_ACCESS_TRANSFER_READ_BIT) };
                d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, br2);
                VkImageCopy ic = {};
                ic.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                ic.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                ic.extent = { sc->extent.width, sc->extent.height, 1 };
                d->CmdCopyImage(cb, sc->stage[pick], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sc->realImg[idx],
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &ic);
                br2[0] = ImgBarrier(sc->realImg[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                                    VK_ACCESS_TRANSFER_WRITE_BIT, 0);
                br2[1] = ImgBarrier(sc->stage[pick], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                    VK_ACCESS_TRANSFER_READ_BIT, 0);
                d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 2, br2);
            }
            else if (R.rt)
            {
                // Realtime queue: the BFI pass as a compute shader into 'mid', then copied to the swap chain image.
                Constants cc = c;
                cc.store = R.store;
                VkImageMemoryBarrier mb = ImgBarrier(R.mid, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT);
                d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &mb);
                d->CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.psoC);
                d->CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.plC, 0, 1, &R.dsC[pick], 0, nullptr);
                d->CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.plC, 1, 1, &R.dsN[pickNew2], 0, nullptr);
                if (warpSet) d->CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.plC, 2, 1, &warpSet, 0, nullptr);
                d->CmdPushConstants(cb, R.plC, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(cc), &cc);
                if (tsOn) d->CmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, R.tsPool, 4 * idx + 2);
                d->CmdDispatch(cb, (sc->extent.width + 7) / 8, (sc->extent.height + 7) / 8, 1);
                if (tsOn) d->CmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, R.tsPool, 4 * idx + 3);
                VkImageMemoryBarrier b2[2] = {
                    ImgBarrier(R.mid, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
                    ImgBarrier(sc->realImg[idx], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT) };
                d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                      0, 0, nullptr, 0, nullptr, 2, b2);
                VkImageCopy ic = {};
                ic.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                ic.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                ic.extent = { sc->extent.width, sc->extent.height, 1 };
                d->CmdCopyImage(cb, R.mid, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sc->realImg[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &ic);
                const bool dumpHere = R.dumpPtr && dumpLeft > 0;
                VkImageMemoryBarrier pb = ImgBarrier(sc->realImg[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                                     dumpHere ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                                                     VK_ACCESS_TRANSFER_WRITE_BIT, dumpHere ? VK_ACCESS_TRANSFER_READ_BIT : 0);
                d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, dumpHere ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                                      0, 0, nullptr, 0, nullptr, 1, &pb);
                if (dumpHere)
                {
                    VkBufferImageCopy bic = {};
                    bic.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                    bic.imageExtent = { sc->extent.width, sc->extent.height, 1 };
                    d->CmdCopyImageToBuffer(cb, sc->realImg[idx], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, R.dumpBuf, 1, &bic);
                    pb = ImgBarrier(sc->realImg[idx], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_READ_BIT, 0);
                    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &pb);
                    dumpNow = true;
                }
                if (((ablOn && c.method < 2) || aplOn) && !measSub && pickId != lastShownId && R.psoMC)
                {
                    Constants mc = cc;
                    mc.gain = s.gain;
                    mc.ceilLin = s.peakNits / 80.0f;
                    VkImageMemoryBarrier qb = ImgBarrier(R.measImg, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT);
                    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &qb);
                    d->CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.psoMC);
                    d->CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.plC, 0, 1, &R.dsM[pick], 0, nullptr);
                    d->CmdPushConstants(cb, R.plC, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(mc), &mc);
                    d->CmdDispatch(cb, 4, 5, 1);   // 32x36: rows 18-35 for the APL Limiter
                    qb = ImgBarrier(R.measImg, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
                    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &qb);
                    VkBufferImageCopy bic = {};
                    bic.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                    bic.imageExtent = { 32, 36, 1 };
                    d->CmdCopyImageToBuffer(cb, R.measImg, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, R.measBuf, 1, &bic);
                    VkBufferMemoryBarrier hb = { VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER };
                    hb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                    hb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
                    hb.srcQueueFamilyIndex = hb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    hb.buffer = R.measBuf;
                    hb.size = VK_WHOLE_SIZE;
                    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &hb, 0, nullptr);
                    measSub = presSub + 1;
                }
            }
            else
            {
                VkRenderPassBeginInfo rbi = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
                rbi.renderPass = R.rp;
                rbi.framebuffer = R.fb[idx];
                rbi.renderArea = { { 0, 0 }, sc->extent };
                d->CmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
                d->CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, R.pso);
                d->CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, R.pl, 0, 1, &R.ds[pick], 0, nullptr);
                d->CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, R.pl, 1, 1, &R.dsN[pickNew2], 0, nullptr);
                if (warpSet) d->CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, R.pl, 2, 1, &warpSet, 0, nullptr);
                d->CmdPushConstants(cb, R.pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(c), &c);
                VkViewport vp = { 0.0f, 0.0f, (float)sc->extent.width, (float)sc->extent.height, 0.0f, 1.0f };
                VkRect2D scis = { { 0, 0 }, sc->extent };
                d->CmdSetViewport(cb, 0, 1, &vp);
                d->CmdSetScissor(cb, 0, 1, &scis);
                if (tsOn) d->CmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, R.tsPool, 4 * idx + 2);
                d->CmdDraw(cb, 3, 1, 0, 0);
                if (tsOn) d->CmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, R.tsPool, 4 * idx + 3);
                d->CmdEndRenderPass(cb);
                if (R.dumpPtr && dumpLeft > 0)
                {
                    VkImageMemoryBarrier db = ImgBarrier(sc->realImg[idx], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                                         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
                    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &db);
                    VkBufferImageCopy bic = {};
                    bic.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                    bic.imageExtent = { sc->extent.width, sc->extent.height, 1 };
                    d->CmdCopyImageToBuffer(cb, sc->realImg[idx], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, R.dumpBuf, 1, &bic);
                    db = ImgBarrier(sc->realImg[idx], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_READ_BIT, 0);
                    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &db);
                    dumpNow = true;
                }
                if (((ablOn && c.method < 2) || aplOn) && !measSub && pickId != lastShownId)
                {
                    Constants mc = c;
                    mc.gain = s.gain;                          // brightness at the configured boost
                    mc.ceilLin = s.peakNits / 80.0f;           // and the full ceiling
                    rbi.renderPass = R.rpMeas;
                    rbi.framebuffer = R.measFb;
                    rbi.renderArea = { { 0, 0 }, { 32, 36 } };
                    d->CmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
                    d->CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, R.psoMeas);
                    d->CmdPushConstants(cb, R.pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(mc), &mc);
                    VkViewport mvp = { 0.0f, 0.0f, 32.0f, 36.0f, 0.0f, 1.0f };
                    VkRect2D mrc = { { 0, 0 }, { 32, 36 } };
                    d->CmdSetViewport(cb, 0, 1, &mvp);
                    d->CmdSetScissor(cb, 0, 1, &mrc);
                    d->CmdDraw(cb, 3, 1, 0, 0);
                    d->CmdEndRenderPass(cb);
                    VkBufferImageCopy bic = {};
                    bic.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                    bic.imageExtent = { 32, 36, 1 };
                    d->CmdCopyImageToBuffer(cb, R.measImg, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, R.measBuf, 1, &bic);
                    VkBufferMemoryBarrier hb = { VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER };
                    hb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                    hb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
                    hb.srcQueueFamilyIndex = hb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    hb.buffer = R.measBuf;
                    hb.size = VK_WHOLE_SIZE;
                    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &hb, 0, nullptr);
                    measSub = presSub + 1;
                }
            }
            d->EndCommandBuffer(cb);
            if (tsOn) { R.tsPending[idx] = true; R.tsPasses[idx] = warpTouched; R.tsWarped[idx] = c.warp != 0.0f; }
            presSub++;
            {
                std::lock_guard<std::mutex> l(sc->lock);
                sc->slotReadSub[pick] = presSub;
                if (pickNew2 >= 0) sc->slotReadSub[pickNew2] = presSub;
                if (c.warp != 0.0f && warpPrev >= 0) sc->slotReadSub[warpPrev] = presSub;
            }
            bufSub[idx] = presSub;
            VkPipelineStageFlags waitStage = (copyMode || R.rt) ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
            si.waitSemaphoreCount = 1;
            si.pWaitSemaphores = &acqSem;
            si.pWaitDstStageMask = &waitStage;
            si.commandBufferCount = 1;
            si.pCommandBuffers = &cb;
            si.signalSemaphoreCount = 1;
            si.pSignalSemaphores = &R.done[idx];
            VkResult sr;
            if (R.rt)
            {
                std::lock_guard<std::mutex> l(d->rtLock);
                sr = d->QueueSubmit(d->rtQueue, 1, &si, R.fence[idx]);
            }
            else
            {
                std::lock_guard<std::recursive_mutex> l(d->qlock);
                sr = d->QueueSubmit(d->queue, 1, &si, R.fence[idx]);
            }
            if (sr != VK_SUCCESS)
            {
                LOGE("BFI Presenter: presenter submit failed (%d)", (int)sr);
                sc->status.store((int)sr);
                break;
            }
            if (cycleStartW && cycRepeatW && c.warp != 0.0f && s.warpGuard)
            {
                // The warp guard (as DX, ep10): a filled repeat is drawn anew, and in some games that waits behind the game's
                // own late frame until the refresh is missed. 3 of the last 8 late: repeats shown as they are for a while.
                const double tSub = Now();
                const bool late = tSub - tFence > 0.4 * sc->period.load();
                warpRepHist = (uint8_t)((warpRepHist << 1) | (late ? 1 : 0));
                if (warpRepHistN < 8) warpRepHistN++;
                int n = 0; for (int b = 0; b < 8; b++) n += (warpRepHist >> b) & 1;
                if (warpRepHistN >= 5 && n >= 3)
                {
                    warpRepHoldT = tSub + warpRepHoldS;
                    LOGI("BFI Presenter: frame warp guard: %d of the last %d filled repeats were drawn too late for their refresh (drawing one took "
                         "%.1f ms) -- repeats are shown as they are for %.0f s", n, warpRepHistN, (tSub - tFence) * 1000.0, warpRepHoldS);
                    warpRepHoldS = std::min(300.0, warpRepHoldS * 2.0);
                    warpRepHist = 0; warpRepHistN = 0;
                }
            }
            bufFrame[idx] = pickId;
            bufFrame2[idx] = pickId2;
            bufConst[idx] = c;
            bufValid[idx] = true;
            presentWait = R.done[idx];
            if (dumpNow)
            {
                d->WaitForFences(dev, 1, &R.fence[idx], VK_TRUE, 1000000000ull);
                char name[96];
                snprintf(name, sizeof(name), "BFIPresenterVK_dump_%03d_frame%llu_slot%u.ppm", g_dumpFrames - dumpLeft,
                         (unsigned long long)pickId, c.slot);
                if (FILE *df = fopen((g_outDir + name).c_str(), "wb"))
                {
                    const uint32_t w = sc->extent.width, h = sc->extent.height;
                    const bool bgr = sc->format == VK_FORMAT_B8G8R8A8_UNORM || sc->format == VK_FORMAT_B8G8R8A8_SRGB;
                    fprintf(df, "P6\n%u %u\n255\n", w, h);
                    std::vector<uint8_t> row(w * 3);
                    for (uint32_t y = 0; y < h; y++)
                    {
                        const uint8_t *p = R.dumpPtr + (size_t)y * w * 4;
                        for (uint32_t x = 0; x < w; x++)
                        {
                            row[x * 3 + 0] = p[x * 4 + (bgr ? 2 : 0)];
                            row[x * 3 + 1] = p[x * 4 + 1];
                            row[x * 3 + 2] = p[x * 4 + (bgr ? 0 : 2)];
                        }
                        fwrite(row.data(), 1, row.size(), df);
                    }
                    fclose(df);
                }
                dumpLeft--;
            }
        }
        const double tSub = Now();
        VkPresentInfoKHR pi = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &presentWait;
        pi.swapchainCount = 1;
        pi.pSwapchains = &sc->real;
        pi.pImageIndices = &idx;
        VkResult pr;
        if (R.rt && sc->rtPresent)
        {
            std::lock_guard<std::mutex> l(d->rtLock);
            pr = d->QueuePresentKHR(d->rtQueue, &pi);
        }
        else
        {
            std::lock_guard<std::recursive_mutex> l(d->qlock);
            pr = d->QueuePresentKHR(d->queue, &pi);
        }
        const double tPres = Now();
        sc->lastPresentT.store(tPres);
        if (presents == 0) LOGI("BFI Presenter: first frame presented (%d)", (int)pr);
        if (pr == VK_SUBOPTIMAL_KHR) sc->suboptimal.store(true);
        else if (pr == VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT)
        {
            if (sc->fseHeld) LOGI("BFI Presenter: exclusive fullscreen lost (alt-tab?) -- reacquired when possible");
            sc->fseHeld = false;
        }
        else if (pr != VK_SUCCESS)
        {
            LOGW("BFI Presenter: real swap chain present returned %d -- the game will be asked to recreate it", (int)pr);
            sc->status.store((int)pr);
            break;
        }
        // Presenter submissions known to be finished (game side may reuse
        // staging slots read by them).
        {
            uint64_t doneSub = presSub;
            for (uint32_t i = 0; i < sc->nReal; i++)
                if (bufSub[i] && bufSub[i] <= doneSub && d->GetFenceStatus(dev, R.fence[i]) != VK_SUCCESS)
                    doneSub = bufSub[i] - 1;
            if (doneSub > sc->presDoneSub.load()) sc->presDoneSub.store(doneSub);
        }
        presents++;
        // LCD phase swap: an LCD drives each refresh with the opposite polarity of the one before. With an
        // even cycle (lit, dark) every lit refresh gets the same polarity, the panel sees a DC bias and ions
        // build up in the liquid crystal: image retention ("burn-in") on IPS/VA. Every N seconds the strobe
        // fades to the steady average picture (as the hitch guard shows) over about 0.4 s, repeats one refresh
        // while every refresh looks the same -- invisible -- and fades back; the lit refreshes then sit on
        // the other polarity. Fading keeps the light of every cycle the same, so nothing flickers.
        // LCD gradual saver (see the DX add-on): the lit window drifts later every refresh; after a whole
        // refresh the cycle's last refresh repeats once and the window starts again at the first.
        if (GradualSaverOn(s))
        {
            soften = 0.0f; swapState = 0;
            const double hzG = vb.modeHz > 0.0 ? vb.modeHz : 120.0;
            if (s.frames == 2 && s.lcdHoldSec > 0)
            {
                // 2 frames per cycle: hold, drift, hold. Mid-drift the light is split across both refreshes
                // and motion softens, so the window sits sharp on one refresh for LcdGradualHoldSeconds and
                // only then drifts to the other over LcdGradualDriftSeconds.
                if (gradPhase <= 0.0 && gradHold < 0.0) gradHold = (double)s.lcdHoldSec * hzG;
                if (gradHold > 0.0) gradHold -= 1.0;
                else gradPhase = std::min(1.0, gradPhase + 1.0 / ((double)s.lcdDriftSec * hzG));
            }
            else gradPhase = std::min(1.0, gradPhase + (double)s.frames / ((double)s.lcdGradSec * hzG));
            if (gradPhase >= 1.0 && slotNow == (uint32_t)s.frames - 1)
            {
                phaseShift++;
                gradPhase = 0.0;
                gradHold = -1.0;
            }
        }
        else if (s.lcdSwap && s.enabled && (s.frames % 2) == 0)
        {
            const double tNow = Now();
            const float step = 1.0f / (float)std::max(8, (int)(0.4 * (vb.modeHz > 0.0 ? vb.modeHz : 120.0)));
            if (lastPhaseSwapT <= 0.0) lastPhaseSwapT = tNow;
            if (swapState == 0 && tNow - lastPhaseSwapT >= (double)s.lcdSwapSec) swapState = 1;
            if (swapState == 1)
            {
                soften = std::min(1.0f, soften + step);
                if (soften >= 1.0f && slotNow == (uint32_t)s.frames - 1)
                {
                    phaseShift++;              // the next refresh repeats this slot, at the steady average
                    swapState = 2;
                }
            }
            else if (swapState == 2)
            {
                soften = std::max(0.0f, soften - step);
                if (soften <= 0.0f) { swapState = 0; lastPhaseSwapT = tNow; }   // interval counts full-strobe time
            }
        }
        else { soften = 0.0f; swapState = 0; gradPhase = 0.0; gradHold = -1.0; }
        // QueueDarkRefresh: after the lit refresh of a 2+ refresh cycle, the next one (the same game frame) follows at once.
        // Not with Queue one refresh ahead, the LCD savers, the hitch guard's steady picture, or fewer than 3 real images.
        {
            const double hzP = vb.modeHz > 1.0 ? vb.modeHz : 120.0;
            const bool presOk = pr == VK_SUCCESS || pr == VK_SUBOPTIMAL_KHR;
            if (pairIter)
            {
                // The queued present should return at once. Waited: half a refresh, and a quarter longer than the lit one.
                const double prDur = tPres - tSub;
                pairWaited = prDur > 0.5 / hzP && prDur - pairLitPresS > 0.25 / hzP;
                if (hitchPaused) pairSeen = pairBlocked = pairBadWins = 0;
                else if (!pairOff && tPres - pairStartT >= 5.0)
                {
                    pairSeen++;
                    if (pairWaited) pairBlocked++;
                    if (pairSeen >= 120)
                    {
                        pairBadWins = pairBlocked * 2 > pairSeen ? pairBadWins + 1 : 0;
                        if (pairBadWins >= 2)
                        {
                            pairOff = true;
                            const int retryS = pairRetries < 4 ? 60 << pairRetries : 0;
                            pairRetryT = retryS > 0 ? tPres + retryS : 0.0;
                            char again[64];
                            if (retryS > 0) snprintf(again, sizeof(again), "off for %d min (tries again then)", retryS / 60);
                            else snprintf(again, sizeof(again), "off for this session");
                            LOGW("BFI Presenter: QueueDarkRefresh %s: the queued refresh's present waited in %d of %d pairs (the swap "
                                 "chain took only one pending present, or a frame limiter holds the presenter's presents)",
                                 again, pairBlocked, pairSeen);
                        }
                        else if (pairBlocked > 0 && ++pairLogs <= 20)
                            LOGI("BFI Presenter: QueueDarkRefresh: the queued refresh's present waited in %d of the last %d pairs",
                                 pairBlocked, pairSeen);
                        pairSeen = pairBlocked = 0;
                    }
                }
            }
            else if (s.queueDark && pairOff && pairRetryT > 0.0 && tPres >= pairRetryT)
            {
                pairOff = false;
                pairRetries++;
                pairSeen = pairBlocked = pairBadWins = 0;
                pairStartT = 0.0;
                LOGI("BFI Presenter: QueueDarkRefresh: trying again (try %d of 4)", pairRetries);
            }
            else if (s.queueDark && !pairOff && vblank && s.pacing && !qa && sc->nReal >= 3 && s.enabled && s.frames >= 2 &&
                     slotNow == 0 && !hitchPaused && swapState == 0 && soften <= 0.0f && !GradualSaverOn(s) && presOk)
            {
                pairNext = true;
                pairVbT = tVb;
                pairLitPresS = tPres - tSub;
                if (pairStartT <= 0.0) pairStartT = tPres;
                static bool pairLogged = false;
                if (!pairLogged)
                {
                    pairLogged = true;
                    LOGI("BFI Presenter: QueueDarkRefresh on: the refresh after the lit one is queued with it");
                }
            }
            if (s.queueDark && s.enabled && s.frames >= 2 && !pairOff && !pairIter)
            {
                static bool pairWhyLogged = false;
                const char *why = !s.pacing ? "Wait for vblank is off" : qa ? "Queue one refresh ahead is on" :
                                  sc->nReal < 3 ? "fewer than 3 real swap chain images (presenter buffers)" :
                                  GradualSaverOn(s) ? "an LCD saver is on" : nullptr;
                if (why && !pairWhyLogged && presents > 600)
                {
                    pairWhyLogged = true;
                    LOGI("BFI Presenter: QueueDarkRefresh not used: %s", why);
                }
            }
        }
        if (!vblank && !primeIter)
        {
            sc->tickT.store(Now());
            sc->ticks.fetch_add(1);
            sc->tickCv.notify_all();
        }
        if (qa)
        {
            const double per = 1.0 / (vb.modeHz > 0.0 ? vb.modeHz : 120.0);
            const double blocked = (tAcq - tVb) + (tPres - tSub);
            if (qaPrimed && !primeIter && blocked > 0.5 * per) qaSkipNext = true;       // queue too deep
            if (!primeIter && presents > 1 && Now() - lastT > 1.5 * per) qaPrimed = false;  // fell a refresh behind
            if (!qaPrimed && presents > 0 && !qaSkipNext)
            {
                qaPrimed = true;
                qaSkipWait = true;                       // next iteration: present again without waiting
                secQaPrimes++;
            }
        }

        const double t = Now();
        const double relFlashMs = (pickNewG && pickRelG > 0.0 && t > pickRelG && t - pickRelG < 0.5) ? (t - pickRelG) * 1000.0 : -1.0;
        if (relFlashMs > 0.0) { secRelSum += relFlashMs; secRelN++; }
        if (pickNewG && pickReadyMs > 0.0 && secReadyN < 256) secReady[secReadyN++] = pickReadyMs;
        secPresents++;
        ageSum += (t - pickTime) * 1000.0;
        if (pickNewG && vb.modeHz > 1.0)   // clock drift check: the new frames' arrival phase over one refresh
        {
            const double ang = 6.283185307179586 * (t - pickTime) * vb.modeHz;
            secPhC += cos(ang); secPhS += sin(ang); secPhN++;
        }
        if (!pairIter && t - lastT > 1.5 / (vb.modeHz > 0.0 ? vb.modeHz : 120.0) && presents > 1)   // a missed refresh at the display's own rate
        {
            secLate++; slowLate++;
            lateTimes[lateIdx++ & 3] = t;
        }
        // A queued refresh is late only when it wasn't presented before the vblank it was meant for (two after its lit one's).
        else if (pairIter && pairVbT > 0.0 && t > pairVbT + 1.9 / (vb.modeHz > 0.0 ? vb.modeHz : 120.0))
        {
            secLate++; slowLate++;
            lateTimes[lateIdx++ & 3] = t;
        }
        if (s.hitchGuard && s.enabled)
        {
            // 1.0.55 (as DX's g2): a missed refresh is a vblank left without a present -- the loop woke more than 1.5
            // refreshes after the last vblank it woke at (it waited for the GPU or was held up), or its present was made
            // after the vblank it was meant for. One stall that skipped several refreshes counts once: three within half a
            // second pause BFI. Before, any loop over 1.5 refreshes counted, also when a slow submit still made its vblank
            // (South of Midnight on DX: 193 in 24 s, none missed, BFI paused the whole time). Queued refreshes keep their
            // own check (above); without vblank pacing the loop's timing is used as before.
            bool useVb = false;
            if (s.pacing && vb.modeHz > 1.0)
            {
                useVb = true;
                const double perV = 1.0 / vb.modeHz;
                bool missNow = false;
                if (vblank)
                {
                    if (hgLastVbT > 0.0 && tVb - hgLastVbT > (hgPairSince ? 2.5 : 1.5) * perV) missNow = true;
                    if (tPres > tVb + perV) missNow = true;
                    hgLastVbT = tVb; hgPairSince = false;
                }
                if (pairIter) hgPairSince = true;
                else if (pairIter && pairVbT > 0.0 && t > pairVbT + 1.9 * perV) missNow = true;
                if (missNow) hgMissTimes[hgMissIdx++ & 3] = t;
            }
            const double third = useVb ? hgMissTimes[(hgMissIdx + 1) & 3] : lateTimes[(lateIdx + 1) & 3];
            const bool lateBurst = useVb ? (hgMissIdx >= 3 && t - third < 0.5) : (lateIdx >= 3 && t - third < 0.5);
            const bool stalled = lastNewFrameT > 0.0 && (t - lastNewFrameT) * 1000.0 > s.hitchGapMs;
            if (stalled) secStalled = true;
            if (lateBurst || stalled) hitchUntil = t + 1.0;
            const bool now = t < hitchUntil;
            if (now != hitchPaused)
            {
                hitchPaused = now;
                if (now)
                {
                    const int k = g_vkPauseN.fetch_add(1); g_vkPauseT[k % 8].store(Now());
                    if (g_vkSleepLimitUs.load() > 0 && g_vkFgFactor.load() <= 1 && Now() - g_vkAtSleepOnT.load() >= 2.0)
                    { const int j = g_vkAtSleepPauseN.fetch_add(1); g_vkAtSleepPauseT[j % 8].store(Now()); }
                }
                LOGI("BFI Presenter: hitch guard: BFI %s (%s)", now ? "paused" : "resumed",
                     now ? (stalled ? "game stalled" : "missed refreshes") : "steady again");
            }
        }
        else hitchPaused = false;

        // Presentation health: once a window has covered the game (a launcher's
        // splash screen) or ReShade's menu was open, Windows can stop flipping the
        // presenter's images straight to the display and hand them back late
        // (wait_gpu / acquire over 2 ms) -- the strobe loses its timing and
        // flashes, and it stays that way after the cause is gone. Restarting
        // exclusive fullscreen didn't help (shadPS4); a new swap
        // chain does: the game is asked to rebuild it (Ctrl+Shift+O by hand).
        if ((tFence - tAcq) > 0.002 || (tAcq - tVb) > 0.002) slowCount++;
        {
            const bool mNow = KeyCombo('K');
            // Ctrl+Shift+K: a marker in the log, with a snapshot of the pacing state at the next second, to find
            // a moment the player noticed (a stutter, a lost frame limit) in a long session.
            if (mNow && !kMark) { LOGI("BFI Presenter: ---- Ctrl+Shift+K marker ----"); markReq = true; }
            kMark = mNow;
            const bool kNow = KeyCombo('O');
            // (held keys aren't taken again by the new swap chain's presenter right after a rebuild)
            if (kNow && !kRebuild && t - g_lastRebuildT > 1.0) { rebuildReq = true; LOGI("BFI Presenter: Ctrl+Shift+O -- rebuilding the swap chain"); }
            kRebuild = kNow;
        }
        if (t - slowSecT >= 1.0)
        {
            slowSecT = t;
            // Not while the automatic frame cap tries Refresh or has just switched: the game then runs
            // uncapped for a few seconds and fills the GPU, so images come back late for that reason
            // (RDR2: 20-30 slow returns a second during each try), which a rebuild can't fix.
            const bool capping = capProbe || t - capSwitchT < 3.0;
            // vp10: and only with refreshes missed in that second -- P.T.'s images came back 2.0-2.5 ms late all the time
            // without a single refresh missed, and the rebuilds this set off (each a 1.5 s pause) were all that went wrong.
            const bool bad = slowCount >= 8 && slowLate > 0 && !capping;
            slowRun = bad ? slowRun + 1 : 0;
            if (slowRun == 3)
            {
                LOGI("BFI Presenter: presentation slowed -- %d slow image returns in the last second, 3 s in a row", slowCount);
                sc->winDumpReq.store(true);
            }
            if (afterRebuild)
            {
                goodRun = bad ? 0 : goodRun + 1;
                if (goodRun == 10) { LOGI("BFI Presenter: presentation steady for 10 s after the rebuild"); afterRebuild = false; }
            }
            // A rebuild that didn't help (slow again within a minute: the game keeps the GPU busy, not
            // the desktop compositor) makes the next one wait twice as long; after 3 in a row automatic
            // recovery stops for the session (Indiana Jones with heavy settings: a rebuild every 20-30 s).
            if (g_rebuildMisses > 0 && g_rebuildMisses < 2 && t - g_lastAutoRebuildT > 180.0) { g_rebuildMisses = 0; g_rebuildGap = 20.0; }
            // 5 s: with the game close to its video memory budget presentation slows for 2-3 s now and then and
            // recovers by itself (Indiana Jones); a rebuild there only adds a hitch.
            // The game's clock drifting against the display: the slow returns come and go with the drift (ICO), and a
            // rebuild only adds a hitch.
            if (s.vkAutoRecover && slowRun == 5 && drift.on)
                LOGI("BFI Presenter: automatic recovery -- not rebuilding: the slow returns follow the game's clock drift (set the display to %.2f Hz)",
                     drift.suggestHz);
            if (s.vkAutoRecover && slowRun >= 5 && !rebuildReq && g_rebuildMisses < 2 && !drift.on)
            {
                if (t - g_lastRebuildT >= g_rebuildGap)
                {
                    if (t - g_lastAutoRebuildT < g_rebuildGap + 60.0)
                    {
                        g_rebuildMisses++;
                        g_rebuildGap = g_rebuildGap * 2.0 > 160.0 ? 160.0 : g_rebuildGap * 2.0;
                    }
                    // vp5: 2, not 3 -- each rebuild costs about 10 s of missed refreshes while the presenter starts again
                    // (Indiana Jones without frame generation: 110-120 in the first 10 s after each one).
                    if (g_rebuildMisses >= 2)
                        LOGI("BFI Presenter: automatic recovery stopped for this session -- 2 rebuilds in a row didn't help. The game "
                             "probably keeps the GPU busy: lower its settings, or start Steam / the game as administrator for a "
                             "realtime presenter queue. Ctrl+Shift+O still rebuilds by hand.");
                    else
                    {
                        rebuildReq = true;
                        g_lastAutoRebuildT = t;
                        LOGI("BFI Presenter: automatic recovery -- rebuilding the swap chain%s",
                             g_rebuildMisses ? " (the last one didn't help for long: the next waits longer)" : "");
                    }
                }
                else if (slowRun == 5)
                    LOGI("BFI Presenter: automatic recovery -- waiting: the last rebuild was %.0f s ago (%.0f s apart)", t - g_lastRebuildT,
                         g_rebuildGap);
            }
            lastSlow = slowCount; slowCount = 0; slowLate = 0;
        }
        // 1.0.57: the CRT hand-off turned on while the game runs: its textures and passes are made with the swap chain, so
        // until then CRT-Standalone leaves its pattern to the presenter and nobody draws it -- the swap chain is rebuilt once
        g_crtReady.store(R.crt.ok ? 1 : !R.rt ? 2 : 0, std::memory_order_relaxed);   // 2: no compute queue for the presenter
        if (!s.crtHandoff) g_crtRebuildAsked = false;
        else if (!R.crt.ok && R.rt && !g_crtRebuildAsked && crtvk::state.load() == 2 && !rebuildReq && t - g_lastRebuildT > 2.0)
        {
            g_crtRebuildAsked = true; rebuildReq = true;
            LOGI("BFI Presenter: CRT hand-off turned on while the game runs -- rebuilding the swap chain to make its passes");
        }
        if (rebuildReq)
        {
            g_lastRebuildT = t;
            LOGI("BFI Presenter: the game is asked to rebuild its swap chain (presentation recovery)");
            sc->status.store((int)VK_ERROR_OUT_OF_DATE_KHR);
            break;
        }

        if (t - secStart >= 1.0)
        {
            std::lock_guard<std::mutex> l(g_cfgLock);
            g_status.refreshHz  = secPresents / (t - secStart);
            const int stagedSec = sc->staged.exchange(0);
            g_status.gameFps    = stagedSec / (t - secStart);
            g_status.frameAgeMs = secPresents ? ageSum / secPresents : 0.0;
            const double phase = secPhN ? atan2(secPhS, secPhC) : NAN;
            secPhC = secPhS = 0.0; secPhN = 0;
            if (drift.Second(stagedSec, secPresents, phase, vb.modeHz, g_status.fgActive != 0))
            {
                if (drift.on)
                    LOGW("BFI Presenter: the game runs at %.2f fps on a clock of its own, the display at %.2f Hz -- its frames drift "
                         "against the strobe cycle (a game frame slips about every %.0f s: stutter, and flashes when it lines up with "
                         "the flip; a rebuild can't help). Set the display to %.2f Hz for this game.",
                         drift.gameFps, vb.modeHz, drift.slipS, drift.suggestHz);
                else LOGI("BFI Presenter: the game's frames match the display rate again");
            }
            g_status.driftOn = drift.on ? 1 : 0;
            g_status.driftFps = drift.gameFps; g_status.driftHz = vb.modeHz;
            g_status.driftSuggest = drift.suggestHz; g_status.driftSlip = drift.slipS;
            g_status.late       = secLate;
            // A frame limiter acting on the presenter's own presents (RTSS,
            // the NVIDIA "Max Frame Rate" setting): a little under the display
            // rate, with no single refresh late enough to count as missed. The
            // strobe then slips a refresh every half second or so (flicker).
            {
                const double prate = secPresents / (t - secStart);
                const double hz = vb.modeHz;
                limitSecs = (s.pacing && hz > 0.0 && prate < 0.985 * hz && prate > 0.5 * hz && secLate < 3) ? limitSecs + 1 : 0;
                if (limitSecs == 3 && !limitLogged)
                {
                    limitLogged = true;
                    LOGW("BFI Presenter: the presenter is held to %.1f presents/s on a %.0f Hz display -- a frame limiter is "
                         "acting on it (RTSS limit, or NVIDIA Control Panel / NVIDIA app 'Max Frame Rate', global or for this exe), or VRR (G-SYNC) "
                         "or Windows' dynamic refresh rate slows the display. "
                         "Turn off whichever applies for this game: the strobe slips a refresh about %.0f times a second, which shows as flicker.",
                         prate, hz, hz - prate);
                }
                g_status.limitSuspect = limitSecs >= 3;
            }
            g_status.frameRepeats = secFrameRepeats;
            g_status.picRepeats = secPicRepeats;
            g_status.ipBetween = secIpBetween;
            g_status.frameSkips   = secFrameSkips;
            {
                const int wOn = !s.frameWarp ? 0 : !R.warp.ok ? -1 : warpClock.engaged ? 2 : 1;
                static int warpWas = 0;
                static double warpLogT = 0.0;
                if (wOn != warpWas && (wOn == 2 || warpWas == 2) && t - warpLogT > 5.0)
                {
                    if (wOn == 2) LOGI("BFI Presenter: frame warp at work (fill missing frames): the game makes %.0f%% of the strobe rate", warpClock.rate * 100.0);
                    else LOGI("BFI Presenter: frame warp waiting (%s)", !s.frameWarp ? "switched off"
                              : warpClock.rate > 0.0 ? "the game's frame rate is outside its range" : "no steady frame rate");
                    warpLogT = t;
                    warpWas = wOn;
                }
                else if (wOn != 2 && warpWas != 2) warpWas = wOn;
                g_status.warpOn = wOn;
                g_status.warpCycles = secWarpCycles;
                g_status.warpAvg = secWarpCycles ? secWarpSum / secWarpCycles : 0.0;
                g_status.warpRate = warpClock.rate;
                g_status.warpSrc = secWarpGame > 0 ? (gvk::State() == 1 ? 1 : 2) : 0;
                g_status.warpGameState = gvk::State();
                // which motion moves the picture, logged when it changes (as DX)
                {
                    static int srcWas = -1;
                    const int src = secWarpCycles ? (secWarpGame * 2 >= secWarpCycles ? g_status.warpSrc : 0) : -1;
                    if (src >= 0 && src != srcWas)
                    {
                        srcWas = src;
                        LOGI("BFI Presenter: frame warp moves the picture with %s (%d of %d cycles in the last second)",
                             src == 1 ? "the game's own motion vectors and depth" : src == 2 ? "the game's own motion vectors (no depth)"
                             : "the motion measured from the picture", src ? secWarpGame : secWarpCycles - secWarpGame, secWarpCycles);
                    }
                }
                winWarpCut += secWarpCut; winWarpLb += secWarpLb; winWarpHeld += secWarpHeld;
                if (t - winCutT >= 10.0)
                {
                    static int cutLogs = 0;
                    if ((winWarpCut || winWarpLb || winWarpHeld) && cutLogs++ < 60)
                        LOGI("BFI Presenter: frame warp, last %.0f s: %d strobe cycles not filled (%d camera cuts flagged by the game, %d letterboxed "
                             "cutscene), %d repeats shown as they are (the warp guard)", t - winCutT, winWarpCut + winWarpLb, winWarpCut, winWarpLb, winWarpHeld);
                    winWarpCut = winWarpLb = winWarpHeld = 0; winCutT = t;
                }
                gvk::Tick(t);
#ifdef _WIN64
                cin::Want(s.warpInputEase); cin::Install(); if (s.warpInputEase) cin::EaseLog(); cin::Retry();   // FrameWarpInputEase
#endif
                secWarpCycles = 0; secWarpSum = 0.0; secWarpGame = 0; secWarpCut = 0; secWarpLb = 0; secWarpHeld = 0;
                g_dilAhead.store(secDilAhead, std::memory_order_relaxed); secDilAhead = 0.0f;
            }
            Osd::AddSecond(secFrameSkips, g_status.ipNow > 0 ? secPicRepeats : secFrameRepeats, secLate, Now());   // interpolation: real repeats only
            g_status.unevenRep    = secRepU;
            g_status.qaPrimes     = secQaPrimes;
            g_status.qaSkips      = secQaSkips;
            secQaPrimes = secQaSkips = 0;
            g_status.unevenSkip   = secSkipU;
            g_status.slotWaits    = sc->slotWaits.exchange(0);
            g_status.reused       = secReused;
            g_status.hitchPaused  = hitchPaused;
            {
                // Flash hint: missed refreshes in 3 of the last 10 seconds, not counting seconds the game
                // stalled (loading); it goes away after 30 s without any.
                const bool fl = s.enabled && !secStalled && secLate > 0;
                flashWin[flashIdx++ % 10] = fl ? 1 : 0;
                if (fl) flashLastT = t;
                int nfl = 0;
                for (int k = 0; k < 10; k++) nfl += flashWin[k];
                if (!flashOn && nfl >= 3) flashOn = true;
                else if (flashOn && t - flashLastT > 30.0) flashOn = false;
                // 1.0.57 (as DX): the presenter's GPU waits over the last 10 s, the GPU's load, and Queue one refresh ahead
                // automatic -- on once refreshes keep being missed (not with a frame limiter or VRR: queuing doesn't fix
                // those), off after 60 s without a missed refresh or a GPU wait over a refresh
                gpuStallWin[gpuStallIdx % 10] = secStalled ? 0 : secGpuStalls;
                gpuWaitWin[gpuStallIdx++ % 10] = secStalled ? 0.0 : secGpuWaitMax;
                int gst = 0; double gwm = 0.0;
                for (int k = 0; k < 10; k++) { gst += gpuStallWin[k]; gwm = std::max(gwm, gpuWaitWin[k]); }
                g_status.gpuStalls  = gst;
                g_status.gpuWaitMax = gwm * 1000.0;
                g_status.gpuLoad    = g_gpuLoad.Total();
                g_status.gpuGame    = g_gpuLoad.Game();
                // t2: the presenter's long GPU waits keep it on only while the GPU is busy (95 % or more, or unknown) -- with
                // the GPU lighter (Mortal Shell: DLSS Balanced to Performance, -10 %) it goes off after 30 s without a missed
                // refresh, else after 60 s
                // t3: 90 %, the busiest second of the last 10 (Mortal Shell at Balanced read 94-99 %, at Performance ~85 %)
                gpuLoadWin[(gpuStallIdx + 9) % 10] = g_status.gpuLoad;   // this second's slot (the index moved on above)
                double gpuLoadMax = -1.0;
                for (int k = 0; k < 10; k++) gpuLoadMax = std::max(gpuLoadMax, gpuLoadWin[k]);
                const bool qaGpuKnown = gpuLoadMax >= 0.0, qaGpuBusy = !qaGpuKnown || gpuLoadMax >= 90.0;
                if ((fl || (!secStalled && secGpuStalls > 0)) && qaAuto) qaLastNeedT = t;
                if (qaSetting == 2 && s.pacing && s.enabled)
                {
                    if (!qaAuto && nfl >= 3 && !g_status.limitSuspect)   // t2: refreshes missed now (3 of the last 10 s), not the hint still up
                    {
                        qaAuto = true; qaOnT = qaLastNeedT = t;
                        LOGI("BFI Presenter: Queue one refresh ahead (automatic): on -- refreshes missed in %d of the last 10 s "
                             "(GPU %.0f %%, the presenter waited up to %.1f ms behind GPU work)", nfl, g_status.gpuLoad, gwm * 1000.0);
                    }
                    // t4: with the GPU still at 90 % or more it stays on -- once a refresh is queued the misses and the long
                    // waits stop, so going by them alone it went off after a minute and came back 6-18 s later, all along
                    // (Mortal Shell at Balanced, 100 %). Off after 30 s without a missed refresh once the GPU is lighter; with
                    // its load unknown, after 60 s without a missed refresh or a long wait.
                    else if (qaAuto && (qaGpuKnown ? (!qaGpuBusy && t - qaLastNeedT > 30.0) : t - qaLastNeedT > 60.0))
                    {
                        qaAuto = false;
                        LOGI("BFI Presenter: Queue one refresh ahead (automatic): off -- %.0f s without missed refreshes%s (GPU up to %.0f %% in the last 10 s; "
                             "was on %.0f s)", t - qaLastNeedT, qaGpuKnown ? "" : " or long GPU waits", gpuLoadMax, t - qaOnT);
                    }
                }
                else if (qaAuto && qaSetting != 2) qaAuto = false;
                g_status.qaAuto = qaAuto ? 1 : 0;
                secGpuStalls = 0; secGpuWaitMax = 0.0;
                secStalled = false;
                g_status.flashHint = flashOn ? 1 : 0;
            }
            g_status.litAvg       = (s.ablGuard && R.psoMeas) ? litAvg : -1.0;
            g_status.rawAvg       = (s.ablGuard && R.psoMeas) ? rawAvg : -1.0;
            g_status.aplNow       = aplOn ? aplNow : -1.0;
            g_status.aplCut       = aplOn ? lastAplCut : 0.0;
            g_status.ceilInUse    = c.ceilLin * 80.0;
            g_status.outType      = (int)c.outType;
            // Automatic frames ahead (as the D3D12 presenter): 1 normally, 2
            // while the game keeps missing strobe cycles, back to 1 when it has
            // headroom; settles at 2 if it needs 2 again within a minute.
            const long long us = sc->capWaitUs.exchange(0);
            const int n = sc->capWaits.exchange(0);
            const double capWaitMs = n ? us / 1000.0 / n : 0.0;
            {
                // t4: on the strobe-cycle grid, frames ready under 2.5 ms before the lit refresh's pick for 2 s in a row: the release
                // moves 2 ms earlier (at most every 3 s)
                static int capTight = 0;
                static double capNudgeT = 0.0;
                double rp10 = -1.0;
                if (secReadyN >= 10)
                {
                    double tmp[256];
                    std::copy(secReady, secReady + secReadyN, tmp);
                    std::nth_element(tmp, tmp + secReadyN / 10, tmp + secReadyN);
                    rp10 = tmp[secReadyN / 10];
                }
                capTight = 0;   // t7: off -- the ready time is measured to the next refresh's pick (lit or dark), so it spans 0-8 ms whatever the
                // release does: t6 moved the release 2 ms every 3 s for good (Uncharted, 40 fps), each move a chance to cross the lit pick
                (void)rp10;   // t6: 2.5 ms (t4-t5: 1 ms; 40 fps frames ready 2-4 ms before the pick still missed it now and then)
                if (capTight >= 2 && t - capNudgeT >= 3.0)
                {
                    capTight = 0; capNudgeT = t;
                    g_fpsCapShiftUs.fetch_add(-2000);
                    LOGI("BFI Presenter: frame rate cap: frames ready %.1f ms before the lit refresh's pick -- the release moves 2 ms earlier", rp10);
                }
                // t3: the frame rate cap logged when it comes on, changes or goes off
                static float capLogged = 0.0f;
                const float capNow = s.gameCap == 6 ? s.capFps : 0.0f;
                if (fabsf(capNow - capLogged) > 0.05f)
                {
                    if (capNow > 0.0f) LOGI("BFI Presenter: frame rate cap %.1f fps (%.0f us per game frame), held after the game's present", capNow, 1e6 / capNow);
                    else LOGI("BFI Presenter: frame rate cap off");
                    capLogged = capNow;
                }
                static int gridLogged = 0;
                const int gridNow = s.gameCap == 6 ? g_fpsCapGrid.load() : 0;
                if (gridNow != gridLogged)
                {
                    if (gridNow > 0) LOGI("BFI Presenter: frame rate cap: releases placed on the strobe cycle (%d per cycle's grid)", gridNow);
                    else if (s.gameCap == 6) LOGI("BFI Presenter: frame rate cap: on the PC's clock (the rate isn't a simple fraction of the strobe cycle)");
                    gridLogged = gridNow;
                }
            }
            // 1.0.74 (as the DX add-on, t12): the automatic frame rate cap -- the highest rate on the strobe's ladder (strobe x 1/2,
            // 2/3, 3/4, 4/5, 1) up to the slider's that the game holds now. Down when it falls short (3 of 4 s under 95%, or the
            // median of 3 s -- 5 s with a stutter in them -- under 97.5%, or 3 s with no time to spare), straight to a rate it reads;
            // up after 15 s with room for the next rate. Without Reflex's reports here the game's time per frame comes from the
            // GPU load and the presenter's hold. A failed try is blocked 1, 2, 4 ... (at most 10) minutes; only one the GPU was
            // the limit of (90% busy) needs lighter frames next time; one with video memory over the budget isn't counted; a
            // rate held 2 minutes forgets its failures. The new rate goes straight to Even pacing.
            {
                static double autoT = -100.0, upT = -100.0, blockUntil[8] = {}, workEma = 0.0, autoHitchT = -100.0;
                static int shortSecs = 0, edgeSecs = 0, roomSecs = 0, roomMiss = 0, fails[8] = {}, cur = -1, upFrom = -1;
                static double failWork[8] = {}, upWork = 0.0, tryLoad = -1.0, vramT = -100.0;
                static bool tryVram = false;
                static unsigned fullBits = 0; static int fullShort = 0;   // 1.0.77 t10: the seconds the GPU was full, the last 4
                static double needMs[30] = {}, needT[30] = {}; static int needI = 0;   // and what the frames took on the GPU, by its load, the last 30 s
                const double strobe = (vb.modeHz > 1.0 ? vb.modeHz : 120.0) / (s.enabled ? std::max(1, s.frames) : 2);   // 1.0.76: BFI off -- as a 60 Hz strobe (every refresh shows a frame then; the ladder at 120 started at 60 fps, above the 45 set)
                // 1.0.76 (as DX t17): and 3/5 (36 fps at a 60 Hz strobe, held 2-2-1) -- short of 2/3 went down by a quarter (40 -> 30)
                static const double kFrac[6] = { 0.5, 0.6, 2.0 / 3.0, 0.75, 0.8, 1.0 };
                double ladder[6]; int nL = 0;
                for (int i = 0; i < 6; i++)
                {
                    const double v = strobe * kFrac[i];
                    if (v >= 20.0 - 1e-6 && (v <= userCapFps + 0.5 || nL == 0 || (i == 5 && userCapFps >= 0.96 * v))) ladder[nL++] = v;
                }
                static float ceilWas = 0.0f;
                if (cur >= 0 && userCapFps != ceilWas) cur = -1;   // the slider moved: start again from it
                ceilWas = userCapFps;
                { static float was = 0.0f; static int wasA = -1; if (userCap == 6 && (userCapFps != was || s.capFpsAuto != wasA)) { was = userCapFps; wasA = s.capFpsAuto; LOGI("BFI Presenter: frame rate cap set to %.0f fps (%s)", (double)was, wasA ? "the highest rate for Automatic" : "fixed, Automatic off"); } }
                const bool on = userCap == 6 && s.capFpsAuto && !g_status.fgActive && nL > 0;
                if (!on)
                {
                    if (cur >= 0) LOGI("BFI Presenter: automatic frame rate cap off");
                    cur = -1; autoFpsNow = 0.0f; g_status.autoFps = 0.0f; g_autoFps.store(0.0f); g_autoTop.store(false);
                }
                else
                {
                    auto setRate = [&](int k, const char *why)
                    {
                        const double from = cur >= 0 ? ladder[cur] : 0.0;
                        char wtxt[24] = "";
                        cur = k; autoT = t; shortSecs = edgeSecs = roomSecs = roomMiss = 0; fullBits = 0; fullShort = 0;
                        autoFpsNow = (float)ladder[k]; g_status.autoFps = autoFpsNow; g_autoFps.store(autoFpsNow);
                        g_autoTop.store(ladder[k] >= strobe - 0.5);
                        warpClock.hint = ladder[k] / strobe; warpClock.hintUntil = Now() + 2.0;   // straight to Even pacing for 2 s
                        if (from > 0.0) LOGI("BFI Presenter: automatic frame rate cap: %.0f -> %.0f fps (%s; game %.1f fps, its frames take %s, %.1f ms for %.0f fps)", from, ladder[k], why,
                                             g_status.gameFps, workEma > 0.0 ? (snprintf(wtxt, sizeof(wtxt), "%.1f ms", workEma), wtxt) : "not measured yet", 1000.0 / ladder[k], ladder[k]);
                        else
                        {
                            char lad[64] = ""; size_t o = 0;
                            for (int i = 0; i < nL && o < sizeof(lad) - 8; i++) o += snprintf(lad + o, sizeof(lad) - o, "%s%.0f", i ? ", " : "", ladder[i]);
                            LOGI("BFI Presenter: automatic frame rate cap: starts at %.0f fps (rates at a %.0f Hz strobe up to the %.0f fps set: %s fps)", ladder[k], strobe, (double)userCapFps, lad);
                        }
                    };
                    if (cur < 0 || cur >= nL)
                    {
                        for (int i = 0; i < 8; i++) { blockUntil[i] = 0.0; fails[i] = 0; failWork[i] = 0.0; }
                        workEma = 0.0; for (int i = 0; i < 30; i++) needT[i] = -100.0;
                        setRate(nL - 1, "start");
                    }
                    else if (hitchPaused)
                    {
                        // 1.0.78: the hitch guard's pause kept the rate from being judged at all. With the GPU full the presenter itself misses refreshes, so the pause
                        // stayed for as long as the load did (the test game's cap test: 60 set, 32 fps, BFI off for 2.5 minutes). Steady seconds with the GPU full
                        // are no load or hitch: after 4 of them the rate steps down to one with room, as outside a pause
                        static double pT = -100.0, pf[4] = {}; static int pn = 0;
                        const double r = ladder[cur], fps = g_status.gameFps;
                        autoHitchT = t;
                        if (t - pT > 1.5 || t - autoT < 3.0) pn = 0;
                        pT = t;
                        if (g_status.gpuLoad >= 97.0 && fps >= 20.0) pf[pn++ % 4] = fps; else pn = 0;
                        if (pn >= 4 && cur > 0)
                        {
                            double lo = pf[0], hi = pf[0], sum = 0.0;
                            for (double x : pf) { lo = std::min(lo, x); hi = std::max(hi, x); sum += x; }
                            const double mean = sum / 4.0;
                            if (lo >= 0.85 * hi && (mean < 0.97 * r || ladder[cur - 1] >= 0.85 * r))
                            {
                                int k = cur - 1;
                                while (k > 0 && ladder[k] > 0.935 * mean && (ladder[k] > 1.01 * mean || ladder[k - 1] >= 0.85 * ladder[k])) k--;
                                pn = 0;
                                if (t - upT < 20.0 && upFrom >= 0 && cur > upFrom)       // the step up just made didn't hold
                                {
                                    upT = -100.0;
                                    fails[cur] = std::min(fails[cur] + 1, 4); failWork[cur] = upWork;
                                    blockUntil[cur] = t + std::min(600.0, 60.0 * (double)(1 << (fails[cur] - 1)));
                                }
                                setRate(k, "the GPU is full, BFI paused by the hitch guard");
                                autoHitchT = t - 5.0;                          // judged again after 3 s, not 8
                            }
                        }
                    }
                    // 1.0.76 (as DX t17): 8 s after a hitch -- a game streams in the area as play starts after a load and stalls then
                    else if (t - autoT >= 3.0 && t - autoHitchT >= 8.0)
                    {
                        const double r = ladder[cur], fps = g_status.gameFps;
                        if (t - upT < 20.0 && upFrom >= 0 && cur > upFrom)
                        {
                            tryLoad = std::max(tryLoad, g_status.gpuLoad);
                            if (g_status.vramOver) tryVram = true;
                        }
                        if (g_status.vramOver) vramT = t;
                        const bool vramShort = t - vramT < 20.0;
                        if (t - autoT >= 120.0 && fails[cur] > 0)
                        {
                            fails[cur] = 0; failWork[cur] = 0.0; blockUntil[cur] = 0.0;
                            LOGI("BFI Presenter: automatic frame rate cap: %.0f fps held for 2 minutes -- its failed tries are forgotten", r);
                        }
                        { static double sayT = -100.0; if (t - sayT >= 20.0) { sayT = t; LOGI("BFI Presenter: automatic frame rate cap at %.0f fps: game %.1f fps, GPU %.0f %%, its frames %.1f ms", r, fps, g_status.gpuLoad, workEma); } }
                        double work = -1.0;   // the game's time per frame: its GPU share of the period, at least the period less the presenter's hold
                        if (g_status.gpuGame > 0.0) work = g_status.gpuGame / 100.0 * 1000.0 / r;
                        else if (g_status.gpuLoad > 0.0) work = g_status.gpuLoad / 100.0 * 1000.0 / r;
                        if (n > 0) work = std::max(work, 1000.0 / r - capWaitMs);
                        // 1.0.77 t10: the whole GPU load over the frame time. Reflex's GPU time leaves out what runs beside the game's own frame (the
                        // presenter's passes, the desktop): Hellraiser 16.6 ms by the reports where the GPU was busy 20 of 23
                        const double loadMs = g_status.gpuLoad > 0.0 && fps > 0.0 ? g_status.gpuLoad / 100.0 * 1000.0 / fps : -1.0;
                        if (loadMs > 0.0 && fps >= 0.9 * r) { needMs[needI] = loadMs; needT[needI] = t; needI = (needI + 1) % 30; }
                        if (work > 0.0 && fps >= 0.9 * r) workEma = workEma > 0.0 ? 0.7 * workEma + 0.3 * work : work;
                        static double unsettledT = -100.0;
                        if (fps < 0.5 * r) unsettledT = t;
                        static double f5[5] = {}, f5T = -100.0; static int f5n = 0;
                        if (t - f5T > 1.5) f5n = 0;
                        f5T = t;
                        f5[f5n % 5] = fps; f5n++;
                        const int have = std::min(f5n, 5);
                        double srt[5]; for (int i = 0; i < have; i++) srt[i] = f5[(f5n - 1 - i) % 5];
                        std::sort(srt, srt + have);
                        const double fMed = have >= 5 ? srt[2] : r;
                        const bool farBelow = cur > 0 && ladder[cur - 1] < 0.85 * r;
                        // 1.0.77: and below the top rate only when 10% short (Hellraiser: 34 fps of 36 for 3 s took it to 30 and back up 17 s later, four times
                        // in 4 minutes); game frames skipped still step down below
                        const double shortF = farBelow && fabs(r - strobe) >= 0.5 ? 0.90 : 0.95;
                        int under = 0;
                        for (int i = 0; i < std::min(f5n, 4); i++) if (f5[(f5n - 1 - i) % 5] < shortF * r) under++;
                        bool stutter = false;
                        for (int i = 0; i < have; i++) if (f5[(f5n - 1 - i) % 5] < 0.9 * r) stutter = true;
                        double m3 = r;
                        if (have >= 3)
                        {
                            double q[3] = { f5[(f5n - 1) % 5], f5[(f5n - 2) % 5], f5[(f5n - 3) % 5] };
                            std::sort(q, q + 3); m3 = q[1];
                        }
                        const bool settled = t - unsettledT >= 3.0;
                        // t13 (as DX): where the rate below is far (40 -> 30), only under 95% counts and "no time to spare" doesn't step down
                        const double lsF = farBelow ? shortF : 0.975;
                        const bool wellShort = under >= 3, med5Short = have >= 5 && fMed < lsF * r,
                                   littleShort = med5Short || (!stutter && have >= 3 && m3 < lsF * r);
                        shortSecs = (fps >= 0.5 * r && settled && (wellShort || littleShort)) ? 2 : 0;
                        edgeSecs = (!farBelow && fps >= 0.95 * r && n > 0 && capWaitMs < 0.5) ? edgeSecs + 1 : 0;
                        // 1.0.76 t19: at one game frame per strobe cycle (the top rate: no slack, a late frame is a repeated flash and a skipped
                        // frame) 2 or more missed cycles in 3 of the last 5 s step down too -- the game read 57-60 fps there, so "short of the rate"
                        // took 50-100 s while frames were skipped every few seconds (a Vulkan test game: 33 and 37 skipped, 3-8 in a second)
                        static unsigned topMiss = 0;
                        const bool atTop = s.enabled && fabs(r - strobe) < 0.5;   // 1.0.76: with BFI off every refresh is a cycle -- a frame shown twice is no missed cycle
                        // t21: at every rate, by game frames never shown (a Vulkan test game at 45: 1-3 skipped a second for 13 s, then it
                            // stepped up to 48 on "room for it"); at the top rate by repeated cycles as before
                            topMiss = settled && cur > 0 ? (((topMiss << 1) | ((atTop ? secRepU : secFrameSkips) >= 2 ? 1u : 0u)) & 31u) : 0u;
                        const bool topMissed = __builtin_popcount(topMiss) >= 3;
                        if (topMissed) { topMiss = 0; shortSecs = 2; }
                        // 1.0.78 t4: under 10% short with the GPU full is borne for seconds, not for good (the test game's cap test: 33 of 36 fps at 100%
                        // for 17 s, and it would have stayed there): 12 s of it step down as well
                        fullShort = farBelow && settled && fps >= 0.5 * r && fps < 0.95 * r && g_status.gpuLoad >= 97.0 ? fullShort + 1 : std::max(0, fullShort - 2);
                        if (fullShort >= 12) { fullShort = 0; shortSecs = 2; }
                        // t10: the GPU full (97%) in 3 of the last 4 s: the rate is about to be missed, its frames already come unevenly (Hellraiser: 40 fps
                        // at 99% for 12 s before it read short). In all logs so far a step down followed every time. Not where the next rate is far below
                        fullBits = settled && fps >= 0.5 * r ? (((fullBits << 1) | (g_status.gpuLoad >= 97.0 ? 1u : 0u)) & 15u) : 0u;
                        // 1.0.79 t33: and only with a sign that the rate is really about to go (as the DX add-on): under 96% of it, or 2 frames skipped, in
                        // 2 of the last 5 s -- a GPU given less to do lowers its clocks and still reads full
                        static unsigned signBits = 0;
                        signBits = settled ? (((signBits << 1) | ((fps < 0.96 * r || secFrameSkips >= 2) ? 1u : 0u)) & 31u) : 0u;
                        const bool gpuFull = !farBelow && __builtin_popcount(fullBits) >= 3 && __builtin_popcount(signBits) >= 2;
                        if (cur > 0 && (shortSecs >= 2 || edgeSecs >= 3 || gpuFull))
                        {
                            int k = cur - 1;
                            if (shortSecs >= 2)
                            {
                                double reads = 0.0;
                                for (int i = 0; i < std::min(f5n, 4); i++) reads = std::max(reads, f5[(f5n - 1 - i) % 5]);
                                if (!wellShort) reads = med5Short ? fMed : m3;
                                while (k > 0 && ladder[k] > 1.01 * reads) k--;
                                // t10: with some room, not the rate it just about reads (Hellraiser read 47: 48, 45, then 40 -- 17 s of uneven frames); not
                                // past a rate it reads where the one below is far (36 -> 30)
                                const double calm = have >= 3 ? std::min(reads, m3) : reads;
                                while (k > 0 && ladder[k] > 0.935 * calm && ladder[k - 1] >= 0.85 * ladder[k]) k--;
                            }
                            if (t - upT < 20.0 && upFrom >= 0 && cur > upFrom)   // the step up just made failed
                            {
                                upT = -100.0;
                                if (upFrom >= 0 && upFrom < cur && fps >= 0.95 * ladder[upFrom]) k = std::max(k, upFrom);
                                if (!tryVram) fails[cur] = std::min(fails[cur] + 1, 4);
                                const bool gpuFell = tryLoad < 0.0 || tryLoad >= 90.0;
                                // t14: the last try's frame time (t7-t13: the lowest of all tries -- Riven: 40 tried at 15.9 ms in a light spot and failed
                                // when the scene got heavy; it then needed under 14.6 ms and stayed at 30 for good), and only until 2 minutes
                                // after the wait ends: then the waits alone space the tries
                                if (gpuFell && !tryVram) failWork[cur] = upWork;
                                blockUntil[cur] = t + (tryVram ? 60.0 : std::min(600.0, 60.0 * (double)(1 << (std::max(fails[cur], 1) - 1))));
                                if (tryVram) LOGI("BFI Presenter: automatic frame rate cap: %.0f fps didn't hold with video memory over the game's budget -- not counted, tried again in 60 s at the earliest", r);
                                else LOGI("BFI Presenter: automatic frame rate cap: %.0f fps didn't hold -- not tried again for %.0f s (%s; GPU up to %.0f %%)", r, blockUntil[cur] - t,
                                          gpuFell ? "the GPU was the limit: next time its frames must be lighter" : "the GPU had room: the game was held back elsewhere, tried again by time only", tryLoad);
                            }
                            setRate(k, topMissed ? (atTop ? "strobe cycles missed at one game frame per cycle" : "game frames skipped") : shortSecs >= 2 ? "the game fell short" : gpuFull ? "the GPU is full" : "no time to spare");
                        }
                        else if (cur + 1 < nL)
                        {
                            const double next = ladder[cur + 1];
                            // t19: to the top rate (one game frame per strobe cycle) with 15% to spare (a Vulkan test game: stepped up at 14.5-15.5 ms of
                            // 16.7 and skipped frames for minutes); 5% below it, where a rung has slack
                            const double spareF = fabs(next - strobe) < 0.5 ? 0.85 : 0.95;
                            const bool fits = work > 0.0 && workEma < spareF * 1000.0 / next && (failWork[cur + 1] <= 0.0 || t > blockUntil[cur + 1] + 120.0 || workEma < 0.92 * failWork[cur + 1]);
                            const bool ok = fps >= 0.97 * r && fits && secFrameSkips == 0 &&   /* t21: no frame skipped that second */
                                                    t >= blockUntil[cur + 1] && !vramShort;
                            if (ok) { roomSecs++; roomMiss = 0; }
                            else if (roomSecs > 0 && ++roomMiss == 1 && fps >= 0.5 * r) {}   // one second off is forgiven
                            else { roomSecs = 0; roomMiss = 0; }
                            // t10: and the heaviest moments of the last 30 s must fit too, not only the average (Hellraiser: 40 tried in a light spot, short 5 s
                            // later; 9 of the 11 failed tries in the logs so far); the second highest, so one stutter doesn't count. After 60 s with room it is tried anyway
                            double p1 = 0.0, p2 = 0.0;
                            for (int i = 0; i < 30; i++) if (t - needT[i] <= 31.0) { if (needMs[i] > p1) { p2 = p1; p1 = needMs[i]; } else if (needMs[i] > p2) p2 = needMs[i]; }
                            // 1.0.78: heavy moments from before the load fell for good don't count: with 10 s in a row at under 70% of the next rate's time per
                            // frame only those 10 count (a heavy area left: 24-30 s before the first step up, though 48 had room at once)
                            double n1 = 0.0, n2 = 0.0; int nn10 = 0;
                            for (int i = 0; i < 30; i++) if (t - needT[i] <= 10.5) { nn10++; if (needMs[i] > n1) { n2 = n1; n1 = needMs[i]; } else if (needMs[i] > n2) n2 = needMs[i]; }
                            const bool lighter = nn10 >= 9 && n1 < 0.70 * 1000.0 / next;
                            if (lighter) p2 = n2;
                            const bool peakFits = p2 < 0.95 * 1000.0 / next || roomSecs >= 60;
                            // 1.0.78: straight to a rate that clearly fits (the average and the heaviest moments of the last 30 s with 20% to spare, 25% at the
                            // top rate), not one rung every 15 s: after a heavy area it took over a minute from 30 back to 48
                            int up = cur + 1;
                            if (peakFits && p2 > 0.0)
                                for (int i = cur + 2; i < nL; i++)
                                {
                                    const double room = (fabs(ladder[i] - strobe) < 0.5 ? 0.75 : 0.80) * 1000.0 / ladder[i];
                                    if (std::max(workEma, p2) < room && t >= blockUntil[i] && failWork[i] <= 0.0) up = i;
                                }
                            if (roomSecs >= (lighter ? 10 : 15) && peakFits) { upT = t; upFrom = cur; upWork = workEma; tryLoad = -1.0; tryVram = false; setRate(up, "room for it"); }
                        }
                    }
                }
            }
            if (s.autoAhead && s.maxAhead != 0)
            {
                repSum -= repWin[repIdx];
                // Not in the first 8 s after the cap changes (the switch itself makes uneven cycles), as the DX add-on.
                const bool aheadCount = !hitchPaused && fsState != 2 && !learnHoldAhead && t - capSwitchT > 8.0;
                repWin[repIdx] = (s.gameCap >= 1 && s.gameCap != 6 && autoAhead == 1 && aheadCount && ++repSecsRun > 5) ? secRepU : 0;   // only what happened at 1 frame ahead, not while paused (loading) or while the frame-start search tries start times
                repSum += repWin[repIdx];
                repIdx = (repIdx + 1) % 30;
                if (autoAhead == 1)
                {
                    // 1.0.73: at the frame rate cap, flashes without a new frame are expected; the game 10% short of the cap
                    // for 5 s counts instead (as the DX add-on)
                    const bool shortOfCap = s.gameCap == 6 && g_status.gameFps >= 0.5 * s.capFps && g_status.gameFps < 0.9 * s.capFps;   // t2: not below half the cap (a level load)
                    missSecs = (((secRepU >= 2 && s.gameCap >= 1 && s.gameCap != 6) || shortOfCap) && aheadCount) ? missSecs + 1 : 0;
                    if (missSecs >= (s.gameCap == 6 ? 5 : 3) || repSum >= 6)
                    {
                        if (missSecs < 3)
                            LOGI("BFI Presenter: %d uneven strobe cycles in the last 30 s at 1 frame ahead", repSum);
                        autoAhead = 2; missSecs = 0; spareSecs = 0;
                        for (int r = 0; r < 30; r++) repWin[r] = 0;
                        repSum = 0;
                        aheadLocked = aheadDropT >= 0.0 && t - aheadDropT < 60.0;
                        LOGI("BFI Presenter: automatic frames ahead: 2 (the game kept missing strobe cycles)%s",
                             aheadLocked ? " -- staying at 2 for this session" : "");
                    }
                }
                else
                {
                    {
                        // t11 (DX) / t10 (Vulkan): a new cap or rate lets frames ahead try 1 again: the lock was set under the cap before
                        // (Oblivion: locked at 2 under Refresh rate, then 32 and 40 fps with Reflex's limit at 63-81 % GPU stayed at 2)
                        static int lockCap = -1; static float lockFps = 0.0f;
                        if (s.gameCap != lockCap || (s.gameCap == 6 && s.capFps != lockFps))
                        {
                            if (aheadLocked && lockCap >= 0) LOGI("BFI Presenter: automatic frames ahead: the cap changed -- may try 1 again");
                            aheadLocked = false; aheadDropT = -1.0; lockCap = s.gameCap; lockFps = s.capFps;
                        }
                    }
                    spareSecs = (!aheadLocked && (s.gameCap == 6 ? g_status.gameFps >= 0.97 * s.capFps : secRepU == 0)   /* t3: 0.97 (Vulkan t2: 39.5-40.0 of 40 fps at half the GPU, stayed at 2) */ && capWaitMs > 6.0) ? spareSecs + 1 : 0;
                    if (spareSecs >= 10)
                    {
                        autoAhead = 1; spareSecs = 0; missSecs = 0; aheadDropT = t;
                    for (int r = 0; r < 30; r++) repWin[r] = 0;
                    repSum = 0;
                        LOGI("BFI Presenter: automatic frames ahead: 1 (headroom: %.1f ms spare per frame)", capWaitMs);
                    }
                }
                sc->maxAhead.store(autoAhead);
            }
            else sc->maxAhead.store(s.maxAhead);
            g_status.aheadInUse = sc->maxAhead.load();
            {
                const double hzA = vb.modeHz > 0.0 ? vb.modeHz : 0.0;
                bool fg = false;
                // A loaded frame generation DLL: games without Reflex give no other sign of frame generation. Some load
                // one without using it (DriveClub-PC: 60 presented, 60 rendered, frame generation off), so
                // FrameGenDllCheck=0 turns this off, and games that call Reflex's sleep go by its frame counts instead.
                const char *fgDll = nullptr;
#ifdef _WIN32
                for (const char *dll : { "nvngx_dlssg.dll", "sl.dlss_g.dll", "ffx_frameinterpolation_x64.dll", "libxess_fg.dll" })
                    if (!fgDll && GetModuleHandleA(dll)) fgDll = dll;
#endif
                const bool reflexSleeps = Now() - g_vkSleepLastT.load() < 2.0;
                // With Reflex, the DLL still counts until its frame counts have agreed for 3 s: from the start the
                // automatic frame cap would otherwise see frame generation's presents as a game short of the refresh
                // rate and step down for a moment (Indiana Jones, frame generation 2x).
                if (!reflexSleeps) rfxFgKnown = false;
                if (fgDll && s.fgDllCheck && (!reflexSleeps || !rfxFgKnown)) fg = true;
                if ((fgDll != nullptr) != fgWas)
                {
                    fgWas = fgDll != nullptr;
                    if (fgDll && s.autoCap)
                    {
                        if (!s.fgDllCheck) LOGI("BFI Presenter: frame generation DLL loaded (%s) -- not counted (FrameGenDllCheck=0)", fgDll);
                        else if (reflexSleeps) LOGI("BFI Presenter: frame generation DLL loaded (%s) -- going by the game's Reflex frame counts", fgDll);
                        else LOGI("BFI Presenter: frame generation DLL loaded (%s) -- the automatic frame cap stays at Refresh rate "
                                  "(FrameGenDllCheck=0 in the ini if the game doesn't use it)", fgDll);
                    }
                }
                const double fpsA = g_status.gameFps;
                // Each frame presented twice (RPCS3: one Reflex sleep per emulated frame, two presents, no frame
                // generation DLL). The automatic frame cap counted the presents: below 120 while loading, it stepped down
                // to 60 presents, i.e. 30 game frames shown in pairs, until its next try at Refresh rate a minute later
                // (God of War Collection). With the presents doubled the game's own rate decides, so it stays at Refresh.
                static int dupRun = 0;
                bool dupPresents = false;
                // Frame generation from the game's Reflex sleep calls (one per rendered frame): presents well above
                // them. Changed after 3 seconds in a row agree.
                {
                    static int fgCand = 1, fgRun = 0;
                    const long rend = g_vkSleepSec.exchange(0);
                    const bool sleeping = Now() - g_vkSleepLastT.load() < 2.0 && rend > 0;
                    int cand = 1;
                    // Only with a frame generation DLL loaded: RPCS3 calls its Reflex sleep once per emulated frame and
                    // presents each frame twice (God of War Collection: 120 presented, 60 slept), which looks the same, and
                    // the limit for frame generation then held it to 30 game frames a second.
                    // 1.0.76 t20: and only near a whole ratio (2x, 3x, 4x: within 0.2), and not once the game's sleep has been seen not
                    // to come once per frame (the limit at its sleep let it run past). A Vulkan test game slept irregularly (41-46
                    // sleeps at 60-70 fps): 1.5-1.7 presents per sleep read as frame generation 10 times in 2 minutes, and each
                    // time the automatic frame cap went off and started again at 60.
                    const double fgRatio = rend > 0 ? fpsA / rend : 0.0;
                    const bool fgWhole = fabs(fgRatio - std::floor(fgRatio + 0.5)) <= 0.2;
                    static bool fgIrregular = false;
                    // 1.0.79 t27: a clear whole ratio counts after that, too: set at 45 fps by hand before frame generation was found, the
                    // limit let 81 presents through (41 sleeps), was given up, and frame generation stayed unknown for the session (Indiana Jones).
                    const bool fgClear = sleeping && rend >= 15 && fgDll && fgWhole && fgRatio >= 1.8 && !fgIrregular;
                    if (sleeping && fpsA > 1.5 * rend && fgDll && fgWhole && (!g_vkAtSleepBad.load() || fgClear) && !fgIrregular)
                        cand = std::max(2, std::min(4, (int)(fpsA / rend + 0.5)));
                    {
                        const bool d = sleeping && rend > 0 && fpsA > 1.7 * rend && fpsA < 2.3 * rend && !fgDll;
                        dupRun = d ? std::min(dupRun + 1, 10) : std::max(dupRun - 1, 0);
                        static bool dupLogged = false;
                        dupPresents = dupRun >= 3;
                        if (dupPresents && !dupLogged)
                        {
                            dupLogged = true;
                            LOGI("BFI Presenter: two presents per rendered frame (%.0f presents, %ld Reflex sleeps a second: the game presents each "
                                 "frame twice, or NVIDIA Smooth Motion adds one) -- "
                                 "the automatic frame cap steps down only after 10 s below Refresh rate and tries it again every 10 s", fpsA, rend);
                        }
                    }
                    // A second with far fewer presents than rendered frames is a stall or a rebuilt swap chain (its first
                    // second: 3 presented, 34 rendered), not frame generation switching off: it doesn't count. It switched
                    // the limit off after every rebuild in Indiana Jones.
                    // Slowed presentation (8+ slow image returns): frame generation drops its generated frames for a
                    // few seconds and comes back by itself (Indiana Jones close to its video memory budget), so those
                    // seconds don't count either: the limit stays on instead of going off and on again.
                    const bool stallSec = hitchPaused || (sleeping && fpsA < 0.8 * rend) || lastSlow >= 8;
                    // Frame generation switched off in the game while presentation is slowed (vp2): presents and rendered
                    // frames match second after second, but the slow image returns kept every second a "stall", so 2x
                    // stayed -- and with it the limit for 2x, 30 rendered fps, through every swap chain rebuild (Indiana
                    // Jones). 4 such seconds in a row count as frame generation off.
                    static int noFgRun = 0;
                    const bool oneToOne = sleeping && rend >= 20 && fpsA >= 0.8 * rend && fpsA <= 1.25 * rend;
                    noFgRun = (stallSec && oneToOne && g_vkFgFactor.load() > 1) ? noFgRun + 1 : 0;
                    // And the other way round (1.0.79 t27): slow image returns every second from the start kept frame generation from being
                    // found (Indiana Jones: 81 presented, 41 rendered for minutes). It drops frames then, not makes them up: 4 such seconds
                    // at a clear whole ratio are enough.
                    static int fgSlowRun = 0;
                    fgSlowRun = (stallSec && !hitchPaused && fgClear && g_vkFgFactor.load() <= 1) ? fgSlowRun + 1 : 0;
                    if (fgSlowRun >= 4) { fgCand = cand; fgRun = 3; fgSlowRun = 0; }
                    else if (noFgRun >= 4) { cand = 1; fgCand = 1; fgRun = 3; noFgRun = 0; }
                    else if (stallSec) cand = fgCand;
                    else { fgRun = cand == fgCand ? fgRun + 1 : 1; fgCand = cand; }
                    // 1.0.79 t28: found before in this session: the first clear second is enough. After each menu (Indiana Jones switches
                    // frame generation off there) the game ran at 80 and more without its limit for 3 s.
                    static bool fgSeen = false;
                    if (fgSeen && !stallSec && fgClear && g_vkFgFactor.load() <= 1) { fgCand = cand; fgRun = 3; }
                    if (fgRun >= 3 && cand > 1 && fgClear) fgSeen = true;
                    // Slowed presentation in the last 3 seconds (slow image returns).
                    static int slowWin = 0;
                    slowWin = ((slowWin << 1) | (lastSlow >= 8 ? 1 : 0)) & 7;
                    if (fgRun >= 3 && sleeping) rfxFgKnown = true;
                    // t20: frame generation found and lost 3 times within a minute each -- the sleeps don't count frames in this game:
                    // not looked for again this session
                    {
                        static double fgOnT[3] = { -1e9, -1e9, -1e9 }; static int fgOnN = 0;
                        // Not when presents and rendered frames then match (t28): that is the game switching it off, in its menu for one.
                        const bool fgSwitchedOff = rend > 0 && fgRatio > 0.9 && fgRatio < 1.1;
                        if (fgRun >= 3 && g_vkFgFactor.load() > 1 && cand == 1 && !fgSwitchedOff && !fgIrregular)
                        {
                            fgOnT[fgOnN++ % 3] = Now();
                            if (fgOnN >= 3 && Now() - std::min(fgOnT[0], std::min(fgOnT[1], fgOnT[2])) < 180.0)
                            {
                                fgIrregular = true;
                                LOGI("BFI Presenter: frame generation found and lost 3 times in 3 minutes -- the game's Reflex sleeps don't come once per rendered frame; not looked for again this session");
                            }
                        }
                    }
                    if (fgRun >= 3 && g_vkFgFactor.load() != cand)
                    {
                        g_vkFgFactor.store(cand);
                        LOGI("BFI Presenter: frame generation %s (Reflex: %.0f presented, %ld rendered a second%s)",
                             cand > 1 ? "active" : "not active", fpsA, rend, stallSec ? ", presentation slowed" : "");
                    }
                    const int f = g_vkFgFactor.load();
                    if (f > 1) fg = true;
                    // Refresh cap + automatic frame cap with frame generation: one presented frame per strobe cycle. The frame rate cap,
                    // which stands aside then, too (1.0.79 t27: nothing held the game with it).
                    // Only while that leaves at least ~30 rendered fps: Indiana Jones at 3x (20 rendered for 60 presented at
                    // 120 Hz) lagged and presented unevenly; at 2x (30 for 60) it was smooth. Otherwise the Refresh cap stays.
                    int want = 0;
                    const double baseFps = hzA > 0.0 ? hzA / s.frames / f : 0.0;
                    static int lowLogged = 0;
                    if (f > 1 && sleeping && ((s.autoCap && userCap == 1) || userCap == 6) && s.frames >= 2 && s.enabled && hzA > 0.0 && !g_vkRfxBad.load())
                    {
                        if (baseFps >= 28.0) want = (int)(1e6 * s.frames / hzA * f + 0.5);
                        else if (lowLogged != f)
                        {
                            lowLogged = f;
                            LOGI("BFI Presenter: frame generation %dx: one presented frame per strobe cycle would leave %.0f rendered fps "
                                 "-- the Refresh rate cap stays (use 2x for the Reflex frame limit)", f, baseFps);
                        }
                    }
                    // Without frame generation (ReflexLimitAtSleep, as the DX add-on since 1.0.35): once the automatic frame cap
                    // has stepped down to one game frame per strobe cycle, a game that calls its Reflex sleep is paced there,
                    // before it reads input for the next frame, instead of being held in its present with the finished frame
                    // waiting. Not while the cap tries Refresh rate, and not for a game that presents each frame twice (RPCS3:
                    // one sleep per emulated frame).
                    else if (f == 1 && !fgClear && sleeping && s.reflexAtSleep && !g_vkAtSleepBad.load() && s.autoCap && userCap == 1 && s.frames >= 2 && s.enabled && hzA > 0.0 &&
                             !g_vkRfxBad.load() && sc->autoCapDown.load() && !capProbe && !dupPresents)
                        want = (int)(1e6 * s.frames / hzA + 0.5);
                    // 1.0.76 t18: the frame rate cap (cap 6, its own rate or the automatic one) at the game's Reflex sleep too, as the
                    // DX add-on holds it at the frame start since 1.0.73 -- held only after the game's present, the game's Reflex
                    // sleep still started each frame when the GPU was ready, so its frames began (and read the time) unevenly:
                    // 36 fps held, yet it didn't look even (a Vulkan test game, 23:40). The hold after the present stays.
                    else if (f == 1 && !fgClear && sleeping && s.reflexAtSleep && !g_vkAtSleepBad.load() && userCap == 6 && s.capFps >= 20.0f && s.enabled &&
                             !g_vkRfxBad.load() && !dupPresents)
                        want = (int)(1e6 / s.capFps + 0.5);
                    static double onT = 0.0, fpsOn = 0.0; static int badSecs = 0;
                    // Back-off (vp3, vp4): without frame generation, a game that leaves the GPU no room (Indiana Jones at 60
                    // of about 65 fps) has its frames lined up to finish just before the flash -- right when the presenter
                    // draws. The presenter's refreshes then came late: 25 hitch-guard pauses in 100 s, against 1 with the
                    // presenter's own cap. 3 pauses within 60 s while the limit was on switch it off for the session.
                    if (f == 1 && want > 0 && !g_vkAtSleepBad.load())
                    {
                        const int np = VkAtSleepPausesSince(Now() - 60.0);
                        if (np >= 3 && !g_vkAtSleepBad.exchange(true))
                        {
                            want = 0;
                            LOGW("BFI Presenter: frame limit at the game's Reflex sleep: BFI paused %d times in the last 60 s while it was on "
                                 "(missed refreshes: the GPU leaves the presenter too little room at the flash) -- off for this session; "
                                 "the presenter's frame cap paces the game", np);
                        }
                    }
                    const int was = g_vkSleepLimitUs.exchange(want);
                    if (was <= 0 && want > 0) g_vkAtSleepOnT.store(Now());
                    if ((was > 0) != (want > 0))
                    {
                        LOGI("BFI Presenter: frame limit at the game's Reflex sleep %s (%d us per rendered frame, frame generation %dx)",
                             want > 0 ? "on" : "off", want, f);
                        onT = t; fpsOn = fpsA; badSecs = 0;
                    }
                    else if (want > 0 && was != want)
                        LOGI("BFI Presenter: frame limit at the game's Reflex sleep: %d us per rendered frame (frame generation %dx)", want, f);
                    // Collapse check: under the limit the game should present one frame per strobe cycle. 1.0.61: a real collapse
                    // only (under 30 % of it), not a game GPU-bound at half the cap for a moment (as the D3D presenter).
                    if (want > 0 && !hitchPaused && t - onT >= 1.5 && t - onT < 6.0 && fpsOn > 0.8 * hzA / s.frames && fpsA < 0.3 * hzA / s.frames)
                    {
                        if (++badSecs >= 2)
                        {
                            g_vkRfxBad.store(true); g_vkSleepLimitUs.store(0);
                            LOGW("BFI Presenter: Reflex frame limit (Vulkan): the game fell to %.0f fps under it (%.0f before) -- off "
                                 "for the rest of this session", fpsA, fpsOn);
                        }
                    }
                    else badSecs = 0;
                    // Overshoot check (vp6): the limit has to hold the game, too. Uncharted (Vulkan) ran 54-74 fps under a
                    // 60 fps limit at its Reflex sleep, the sleep not pacing it -- and with the limit on, the presenter takes
                    // every frame. 4 of the last 6 s more than 8% above the limit switch it off for the session; the
                    // presenter's own frame cap then holds the game in its present.
                    {
                        static unsigned fastBits = 0;
                        const double lim = want > 0 ? 1e6 / want * f : 0.0;
                        // Not with frame generation (the presenter's cap doesn't hold it: no cap would be left).
                        const bool fast = f == 1 && !fgClear && want > 0 && was == want && !hitchPaused && t - onT >= 2.0 && lim > 0.0 && fpsA > 1.08 * lim;
                        fastBits = (want > 0 && f == 1) ? (((fastBits << 1) | (fast ? 1u : 0u)) & 63u) : 0u;
                        if (__builtin_popcount(fastBits) >= 4)
                        {
                            fastBits = 0;
                            g_vkAtSleepBad.store(true);
                            g_vkSleepLimitUs.store(0);
                            LOGW("BFI Presenter: frame limit at the game's Reflex sleep: the game ran %.0f fps under a %.0f fps limit "
                                 "(its Reflex sleep doesn't pace it; %ld sleeps last second) -- off for this session; the presenter's frame cap "
                                 "paces the game", fpsA, lim, rend);
                        }
                    }
                    // Frames landing on the lit refresh's pick (DX 1.0.39): with the limit keeping its place in the strobe
                    // cycle, a start time on the pick no longer drifts away by itself. 5 or more frames repeated and
                    // skipped in a second -> 2 ms earlier (at most every 4 s); frames ready under 1 ms before the pick
                    // for 3 s in a row while frames go missing -> 3 ms earlier.
                    {
                        static double nudgeNextT = 0.0;
                        static int nudges = 0, tight = 0;
                        // Every move of the frame start, summed, for the check that the alignment isn't going round the cycle.
                        static double alignTot = 0.0;
                        auto shiftBy = [&](int us) { g_vkSleepShiftUs.fetch_add(us); alignTot += us * 1e-6; };
                        // ReflexAlign (as DX 1.0.39) steers without frame generation, at Lowest latency pacing.
                        const bool alignSteers = s.reflexAlign && !g_vkAlignHunted.load() && f == 1 && s.pacingMode == 1;
                        const int rep = g_status.frameRepeats, skp = g_status.frameSkips;
                        double p10 = -1.0;
                        if (secReadyN >= 10)
                        {
                            double tmp[256];
                            std::copy(secReady, secReady + secReadyN, tmp);
                            std::nth_element(tmp, tmp + secReadyN / 10, tmp + secReadyN);
                            p10 = tmp[secReadyN / 10];
                        }
                        const double presCap = hzA > 0.0 ? hzA / s.frames : 0.0;
                        const bool holds = presCap > 0.0 && fpsA > 0.95 * presCap && fpsA < 1.05 * presCap;
                        const bool on = want > 0 && was == want && !hitchPaused && g_vkSleepGrid.load();
                        // Frames ready far ahead of the pick (ReflexAlignCoarse, as DX without frame generation): the grid keeps the
                        // frame start wherever it began, and that can be a whole cycle's wait from the flash (Indiana Jones, 2x:
                        // ready 12-13 ms before the pick, 33 ms from release to flash; 2-4 ms and 21-23 ms where the PC's clock
                        // had drifted it). After 3 s of frames ready more than 8 ms early while the game holds the cap, the frame
                        // start moves later once, to 5 ms before the pick; again each time the limit comes on, at most every 20 s.
                        {
                            static int coarseRun = 0;
                            static double coarseT = -1e9, coarseOnT = -1.0;
                            static bool coarseDone = false;
                            if (onT != coarseOnT) { coarseOnT = onT; coarseDone = false; coarseRun = 0; }
                            const bool enough = secReadyN >= (int)(0.8 * presCap);
                            coarseRun = (on && s.alignCoarse && !alignSteers && !g_vkAlignHunted.load() && holds && !hitchPaused && enough && p10 > 8.0 && rep + skp < 5) ? coarseRun + 1 : 0;
                            if (coarseRun >= 3 && !coarseDone && t - coarseT >= 20.0)
                            {
                                const int us = (int)((p10 - 5.0) * 1000.0);
                                shiftBy(us);
                                coarseDone = true; coarseT = t; coarseRun = 0;
                                LOGI("BFI Presenter: frame limit at the game's Reflex sleep: frames ready %.1f ms before the lit refresh's "
                                     "pick -- the frame start moves %.1f ms later, to 5 ms before it (ReflexAlignCoarse)", p10, us / 1000.0);
                            }
                        }
                        if (on && !alignSteers && rep >= 5 && skp >= 5 && t >= nudgeNextT)
                        {
                            nudgeNextT = t + 4.0; tight = 0;
                            shiftBy(-2000);
                            if (++nudges <= 5)
                                LOGI("BFI Presenter: frame limit at the game's Reflex sleep: game frames arrive at the lit refresh's pick "
                                     "(%d repeated, %d skipped last second) -- 2 ms earlier", rep, skp);
                        }
                        else
                        {
                            tight = (on && f > 1 && holds && p10 >= 0.0 && p10 < 1.0 && rep + skp >= 2) ? tight + 1 : 0;
                            if (tight >= 3)
                            {
                                tight = 0;
                                shiftBy(-3000);
                                LOGI("BFI Presenter: frame limit at the game's Reflex sleep (frame generation): frames ready %.1f ms before "
                                     "the lit refresh's pick, %d repeated -- 3 ms earlier", p10, rep);
                            }
                        }
                        // ReflexAlign (as DX 1.0.39): without frame generation the limit's frame start is steered each second so the
                        // 10th percentile of how long frames wait for the lit refresh's pick comes down to a small target (2 ms):
                        // half the excess at a time, at most 3 ms, after 2 s in a row over it. A frame repeated close to the pick
                        // (under 3 ms) moves it 2 ms earlier and widens the target by 1 ms (at most 5 ms; back down by 0.25 ms
                        // every 30 clean seconds). A step that went past the pick (the wait grew by half a cycle) is undone.
                        {
                            static double alignTarget = 0.002, alignCoolT = 0.0, alignLastStep = 0.0, alignPrevP10 = -1.0, alignLastLog = -1.0;
                            static int alignClean = 0, alignExcess = 0;
                            const double cycA = hzA > 0.0 ? s.frames / hzA : 0.0;
                            const double p10s = p10 >= 0.0 ? p10 * 0.001 : -1.0;
                            const bool enoughA = secReadyN >= (int)(0.8 * presCap);
                            // Going round the strobe cycle (1.5 cycles of moves within 90 s): the game's frames don't follow the
                            // frame start (DX: Returnal). Both alignments stop for this session; the limit keeps its place.
                            {
                                static double hT[96] = {}, hS[96] = {};
                                static int hN = 0;
                                hT[hN % 96] = t; hS[hN % 96] = alignTot; hN++;
                                double span = 0.0;
                                for (int k = 0; k < 96 && k < hN; k++) if (t - hT[k] <= 90.0) span = std::max(span, fabs(alignTot - hS[k]));
                                if (cycA > 0.0 && span >= 1.5 * cycA && !g_vkAlignHunted.exchange(true) &&
                                    (g_vkHuntSteady.store(VkPausesSince(Now() - 90.0) <= 1), true))
                                    LOGI("BFI Presenter: Reflex frame limit alignment went round the strobe cycle (%.0f ms within 90 s): "
                                         "the game's frames don't follow its frame start -- alignment off for this session", span * 1000.0);
                            }
                            if (on && alignSteers && holds && t >= alignCoolT)
                            {
                                if (alignLastStep > 0.0 && p10s >= 0.0 && alignPrevP10 >= 0.0 && p10s - alignPrevP10 > 0.5 * cycA)
                                {
                                    shiftBy(-(int)((alignLastStep + 0.002) * 1e6));
                                    alignTarget = std::min(0.005, alignTarget + 0.001);
                                    alignClean = 0; alignCoolT = t + 2.0; alignLastStep = 0.0;
                                    LOGI("BFI Presenter: Reflex frame limit alignment went past the pick (%.1f -> %.1f ms) -- moved back, "
                                         "target %.1f ms", alignPrevP10 * 1000.0, p10s * 1000.0, alignTarget * 1000.0);
                                }
                                else if (rep >= 2 && (p10s < 0.0 || p10s < 0.003))
                                {
                                    alignLastStep = 0.0;
                                    shiftBy(-2000);
                                    alignTarget = std::min(0.005, alignTarget + 0.001);
                                    alignClean = 0; alignCoolT = t + 2.0;
                                }
                                else if (p10s >= 0.0 && enoughA)
                                {
                                    if (rep == 0 && ++alignClean >= 30 && alignTarget > 0.002) { alignTarget = std::max(0.002, alignTarget - 0.00025); alignClean = 0; }
                                    const double excess = p10s - alignTarget;
                                    alignLastStep = 0.0;
                                    alignExcess = excess > 0.001 ? alignExcess + 1 : 0;
                                    if (alignExcess >= 2)
                                    {
                                        const double step = std::min(0.003, 0.5 * excess);
                                        shiftBy((int)(step * 1e6)); alignLastStep = step;
                                    }
                                    if (alignLastLog < 0.0 || t - alignLastLog > 30.0)
                                    {
                                        alignLastLog = t;
                                        LOGI("BFI Presenter: Reflex frame limit aligned to the flash: game frames ready %.1f ms before the "
                                             "lit refresh's pick (10th percentile; target %.1f ms), wake-up moved %+.1f ms in all",
                                             p10s * 1000.0, alignTarget * 1000.0, alignTot * 1000.0);
                                    }
                                }
                            }
                            else { alignClean = 0; alignLastStep = 0.0; alignExcess = 0; }
                            alignPrevP10 = p10s;

                            // Learned per game (LearnReflexStart, as DX 1.0.43): where the limit's frames settled in the strobe
                            // cycle, and the margin, kept per game, refresh rate, frames per cycle and frame-generation factor; the
                            // next session starts there 2 s after the limit comes on (the shorter way round), and the alignments
                            // go on from there. Saved once the limit has been on for 60 s and its start still for 30 s.
                            {
                                static bool rlWas = false, rlApplied = false, rlGaveUpSaved = false;
                                static double rlOnT = 0.0, rlMoveT = 0.0, rlLastPh = -1.0;
                                static int rlQuiet = 0;
                                if (s.learnPerGame && learnMine.frames <= 0 && hzA > 0.0)
                                {
                                    // With frame generation the cap's own learning doesn't run (capOn): the section is taken here.
                                    if (learnRead.frames == s.frames && fabs(learnRead.hz - hzA) < 0.05) learnMine = learnRead;
                                    else if (want > 0) { learnMine = LearnRec(); learnMine.hz = hzA; learnMine.frames = s.frames; }
                                }
                                const int fgF = std::max(1, std::min(4, f));
                                const bool rlOn = s.learnPerGame && s.learnReflex && learnMine.frames > 0 && want > 0 && g_vkSleepGrid.load() && cycA > 0.0;
                                const int phUs = g_vkSleepPhaseUs.load();
                                const bool phOk = phUs >= 0 && t - g_vkSleepPhaseT.load() < 1.0;
                                if (rlOn && !rlWas) { rlOnT = t; rlApplied = false; rlMoveT = t; rlLastPh = -1.0; rlQuiet = 0; }
                                rlWas = rlOn;
                                if (rlOn && phOk)
                                {
                                    const double ph = phUs * 1e-6;
                                    if (!rlApplied && t - rlOnT >= 2.0)
                                    {
                                        rlApplied = true;
                                        if (learnMine.rfxGaveUp && s.reflexAlign && !g_vkAlignHunted.exchange(true))
                                        {
                                            rlGaveUpSaved = true;
                                            LOGI("BFI Presenter: ReflexAlign off for this session: in an earlier session this game's frames didn't "
                                                 "follow it -- the limit keeps its place");
                                        }
                                        if (learnMine.rfxMs >= 0.0 && learnMine.rfxFg == fgF && learnMine.rfxMs < cycA * 1000.0)
                                        {
                                            double dd = learnMine.rfxMs * 0.001 - ph;
                                            dd = std::fmod(dd + 1.5 * cycA, cycA) - 0.5 * cycA;
                                            if ((int)(dd * 1e6)) shiftBy((int)(dd * 1e6));
                                            if (fgF == 1 && learnMine.rfxMarginMs > 0.0) alignTarget = std::max(alignTarget, std::min(0.008, learnMine.rfxMarginMs * 0.001));
                                            rlMoveT = t; rlLastPh = learnMine.rfxMs * 0.001;
                                            LOGI("BFI Presenter: frame limit at the game's Reflex sleep: start time learned for this game in an earlier "
                                                 "session (start +%.1f ms in the cycle, %.1f ms to spare; moved %+.1f ms)",
                                                 learnMine.rfxMs, learnMine.rfxMarginMs, dd * 1000.0);
                                        }
                                    }
                                    if (rlLastPh < 0.0 || fabs(std::fmod(ph - rlLastPh + 1.5 * cycA, cycA) - 0.5 * cycA) > 0.0003) { rlLastPh = ph; rlMoveT = t; }
                                    rlQuiet = (holds && !hitchPaused && p10 >= 0.0 && rep + skp <= 1) ? rlQuiet + 1 : 0;
                                    if (rlApplied && t - rlOnT >= 60.0 && t - rlMoveT >= 30.0 && rlQuiet >= 5)
                                    {
                                        const double margin = (fgF == 1 && alignSteers) ? alignTarget : 0.005;
                                        const bool changed = learnMine.rfxFg != fgF || learnMine.rfxMs < 0.0 ||
                                                             fabs(std::fmod(ph * 1000.0 - learnMine.rfxMs + 1.5 * cycA * 1000.0, cycA * 1000.0) - 0.5 * cycA * 1000.0) > 0.75 ||
                                                             fabs(margin * 1000.0 - learnMine.rfxMarginMs) > 0.75;
                                        if (changed)
                                        {
                                            learnMine.rfxMs = ph * 1000.0; learnMine.rfxMarginMs = margin * 1000.0; learnMine.rfxFg = fgF;
                                            LearnPost(learnMine);
                                            LOGI("BFI Presenter: frame limit at the game's Reflex sleep: start time kept for this game (start +%.1f ms "
                                                 "in the cycle, %.1f ms to spare, frame generation %dx)", learnMine.rfxMs, learnMine.rfxMarginMs, fgF);
                                        }
                                    }
                                }
                                if (s.learnPerGame && s.learnReflex && learnMine.frames > 0 && g_vkAlignHunted.load() && !rlGaveUpSaved && !learnMine.rfxGaveUp &&
                                    !g_vkHuntSteady.load())
                                {
                                    // Not from a session with missed refreshes: the frames went round because the presenter's
                                    // refreshes were late, not because the game ignores its frame start (vp3, Indiana Jones).
                                    rlGaveUpSaved = true;
                                    LOGI("BFI Presenter: the alignment's give-up is not remembered for this game: BFI was paused for "
                                         "missed refreshes meanwhile");
                                }
                                else if (s.learnPerGame && s.learnReflex && learnMine.frames > 0 && g_vkAlignHunted.load() && !rlGaveUpSaved && !learnMine.rfxGaveUp)
                                {
                                    rlGaveUpSaved = true;
                                    learnMine.rfxGaveUp = 1;
                                    LearnPost(learnMine);
                                }
                            }
                        }
                    }
                    g_status.rfxLimitUs = g_vkSleepLimitUs.load();
                    // The driver's Reflex behind the presenter (bfi_reflex_vk.h)
                    {
                        const double strobe = hzA > 0.0 ? hzA / std::max(1, s.frames) : 0.0;
                        if (!cost::Running())
                        {
                            const double lim = want > 0 ? 1e6 / want * f : 0.0;
                            fgr::Tick(s.fgReflexFix, f > 1, rfx::GameLowLatency(), fpsA, lim > 0.0 && (strobe <= 0.0 || lim < strobe) ? lim : strobe, g_status.gpuLoad);
                        }
                        cost::Tick(fpsA, g_status.gpuLoad, rend, f > 1);
                    }
                    // Video memory over the game's budget: Windows moves part of it to system memory, and the GPU then
                    // stalls now and then (Indiana Jones at 4K with frame generation: presentation slowed, generated
                    // frames dropped, BFI paused and resumed). Over budget 3 of the last 5 seconds; clears after 10 s under.
                    {
                        static int overWin = 0, underSecs = 0;
                        double vu = 0.0, vbud = 0.0;
                        const bool have = VramMB(vu, vbud) && vbud > 0.0;
                        const bool over = have && vu > vbud;
                        overWin = ((overWin << 1) | (over ? 1 : 0)) & 31;
                        int n = 0; for (int b = 0; b < 5; b++) n += (overWin >> b) & 1;
                        underSecs = over ? 0 : underSecs + 1;
                        bool on = g_status.vramOver;
                        if (!on && n >= 3)
                        {
                            on = true;
                            LOGW("BFI Presenter: the game uses more video memory than Windows gives it (%.0f of %.0f MB). Part of it "
                                 "is moved to system memory and the GPU stalls now and then: presentation slows, frame generation "
                                 "drops frames, BFI pauses. Lower the game's texture or memory settings (e.g. texture pool size).",
                                 vu, vbud);
                            if (g_shared.presBuffers == 4 && g_status.realImages >= 4)
                                LOGW("BFI Presenter: the presenter runs 4 buffers; 3 (PresenterBuffers=3) free one full-size image, "
                                     "from the next swap chain");
                        }
                        else if (on && underSecs >= 10)
                        {
                            on = false;
                            LOGI("BFI Presenter: video memory back under the budget (%.0f of %.0f MB)", vu, vbud);
                        }
                        g_status.vramOver = on; g_status.vramUse = vu; g_status.vramBudget = vbud;
                    }
                    // Ctrl+Shift+K snapshot: frame generation's reading and the Reflex limit, video memory.
                    if (markReq)
                    {
                        markReq = false;
                        LOGI("BFI Presenter: marker snapshot: %.0f game presents/s, %ld Reflex sleeps/s, frame generation %dx "
                             "(reading %dx for %d s%s%s), Reflex limit %d us%s, frames ahead %d, %d slow image returns, "
                             "refreshes %.0f/s, video memory %.0f of %.0f MB",
                             fpsA, rend, f, cand, fgRun, hitchPaused ? ", hitch paused" : "", stallSec ? ", not counted" : "",
                             want, g_vkRfxBad.load() ? " (off for the session)" : "", (int)sc->maxAhead.load(), lastSlow,
                             g_status.refreshHz, g_status.vramUse, g_status.vramBudget);
                    }
                }
                bool down = sc->autoCapDown.load();
                // Each frame presented twice (RPCS3): the cap still steps down when the game falls between the two
                // (an RPCS3 game at 70-80 presents, 35-40 frames, picked unevenly by 60 strobe cycles) -- then 60
                // presents, each frame over two strobe cycles. Its tries at Refresh rate stay 20 s apart instead of
                // growing: a game running at 60 frames dips only while loading (God of War Collection stayed at 30 fps
                // for a minute when the cap stepped down there).
                static bool dupSeen = false;
                if (dupPresents) dupSeen = true;
                const bool capOn = s.autoCap && userCap == 1 && s.frames >= 2 && s.enabled && hzA > 0.0 && !fg;
                // "Forget this game": the cap and the frame start start over (the section is deleted on the helper thread).
                if (g_learnForgetNow.exchange(false))
                {
                    learnMine = LearnRec(); learnMine.hz = hzA; learnMine.frames = s.frames;
                    learnSavedDown = -1; learnApply = false;
                    if (down || capProbe) { down = capProbe = false; capDownSecs = 0; capSwitchT = t; probeWait = 30.0; }
                    fsKeptLead = -1.0; fsOffT = -1e9;
                    if (fsState != 0) { fsState = 0; sc->fsOn.store(false); sc->fsCtl.store(false); }
                    LOGI("BFI Presenter: remembered data for this game cleared -- the automatic frame cap starts over");
                    g_tuneDilRead = 0;                    // the self-tune starts again from the slider (1.0.76 test)
                    if (ipLearnedEven) { ipEvenStick = ipLearnedEven = false; ipToEven = 0; }   // Automatic chooses again
                }
                learnHoldAhead = false;
                if (s.learnPerGame)
                {
                    const int g = LearnFetch(learnGen, learnRead);
                    if (g != learnGen)
                    {
                        // A game (window title) read: start from what it learned once its refresh rate is known.
                        learnGen = g; learnApply = true; learnSavedDown = -1; learnMine = LearnRec();
                        g_tuneDilRead = (learnRead.tuneDil >= 1 && learnRead.tuneDil <= 21) ? learnRead.tuneDil : 0;
                    }
                    learnWarm = capOn ? learnWarm + 1 : 0;
                    learnHoldAhead = learnApply && capOn && learnRead.down == 1 && learnRead.frames == s.frames && fabs(learnRead.hz - hzA) < 0.05;
                    if (learnApply && capOn && learnWarm >= 5)
                    {
                        learnApply = false; learnHoldAhead = false;
                        if (learnRead.frames == s.frames && fabs(learnRead.hz - hzA) < 0.05)
                        {
                            learnMine = learnRead;
                            learnSavedDown = learnRead.down;
                            if (learnRead.down == 1 && !down && !capProbe)
                            {
                                down = true; capDownSecs = 0; capSwitchT = t; probeWait = 60.0;
                                LOGI("BFI Presenter: automatic frame cap: one game frame per strobe cycle (%.0f fps) -- learned for this game "
                                     "in an earlier session; next try at Refresh rate in 60 s", hzA / s.frames);
                            }
                            // The frame-start check already running (the cap stepped down by itself first): from the learned start instead.
                            if ((fsState == 1 || fsState == 2) && learnRead.fsMs != 0.0) { fsState = 0; sc->fsOn.store(false); }
                        }
                        learnMine.hz = hzA; learnMine.frames = s.frames;
                        // What this session already found (the cap stepped down, a start time found) is saved as it settles.
                        if (fsState == 3) { learnMine.fsMs = fsLeadCur * 1000.0; learnMine.bestMs = fsBestMs; LearnPost(learnMine); }
                    }
                }
                // Each frame presented twice (RPCS3): stepping down halves the game's own frame rate (60 -> 30), far more
                // than the unevenness of a game just short of 60 (MotorStorm at 113 of 120 presents went to 30 for 20 s at
                // a time). Those step down only well below it -- 85% of the refresh rate, about 51 game fps at 120 Hz --
                // and a try at Refresh rate that holds 85% is good enough to stay there.
                const double capHoldFrac = dupSeen ? 0.85 : 0.95;
                if (capOn)
                {
                    if (capProbe)
                    {
                        // Trying Refresh: the first second still counts frames from the cap.
                        probeSecs++;
                        if (probeSecs >= 2 && fpsA >= capHoldFrac * hzA && !hitchPaused) probeGood++;
                        if (probeSecs >= 4)
                        {
                            capProbe = false; capDownSecs = 0; capSwitchT = t;
                            if (probeGood >= 2)
                            {
                                // probeWait is kept: it is reset only after a stay at Refresh rate of 30 s or more (below)
                                capUpT = t;
                                LOGI("BFI Presenter: automatic frame cap: Refresh rate -- the game holds %.0f fps", fpsA);
                            }
                            else
                            {
                                down = true;
                                probeWait = probeWait * 2.0 > 120.0 ? 120.0 : probeWait * 2.0;
                                // Far from the refresh rate (under 80%): each try is seconds of uneven frames (P.T.-PC at 72 of
                                // 120: 5 s with every eighth frame skipped), so the next one waits 5 minutes (as the DX add-on).
                                // Exactly the strobe rate is a limit of the game's own (an intro, a menu), not a struggle: tries
                                // every 30 s cost nothing there (as the DX add-on).
                                // ... but a game locked to the strobe rate all along (ICO at 60) pays for each try with 4 s of
                                // frames off the strobe cycle: after two such tries in a row the next waits 5 minutes. Not
                                // saved: a new session tries every 30 s again.
                                const bool exact = fabs(fpsA - hzA / s.frames) < 0.02 * hzA / s.frames;
                                exactProbes = exact ? exactProbes + 1 : 0;
                                if (exact) probeWait = exactProbes >= 2 ? 300.0 : 30.0;
                                else if (fpsA < 0.8 * hzA) probeWait = 300.0;
                                if (exactProbes == 2)
                                    LOGI("BFI Presenter: automatic frame cap: the game stays at exactly %.0f fps (a limit of its own) -- "
                                         "tries at Refresh rate every 5 minutes from now; set the cap to One game frame per strobe "
                                         "cycle to stop them", hzA / s.frames);
                                LOGI("BFI Presenter: automatic frame cap: still one game frame per strobe cycle (%.0f fps of %.0f "
                                     "at Refresh); next try in %.0f s", fpsA, hzA, dupSeen ? std::min(probeWait, 10.0) : probeWait);
                            }
                        }
                    }
                    else if (!down)
                    {
                        // Not in the first 10 s after the presenter starts: the game is still warming up (as the DX add-on).
                        capDownSecs = (!hitchPaused && t - runStartT > 10.0 && fpsA > 0.3 * hzA / s.frames && fpsA < capHoldFrac * hzA) ? capDownSecs + 1 : 0;
                        // 1.0.45: a game with two presents per rendered frame (NVIDIA Smooth Motion in MotorStorm: Pacific Rift,
                        // through RPCS3), or that held Refresh rate in an earlier session, steps
                        // down only after 10 s below: a short dip (MotorStorm: Pacific Rift at each race start, 3-4 s at 36-41
                        // frames a second) is loading, not a struggle, and stepping down there halved the race's first 20 s to
                        // 30 game frames a second.
                        const bool heldRefresh = dupSeen || (s.learnPerGame && learnMine.frames > 0 && learnSavedDown == 0);
                        if (capDownSecs >= (heldRefresh ? 10 : 3) && t - capSwitchT > 3.0)
                        {
                            // Down again soon after going back up: the game is close to the limit, so the next try waits
                            // longer; well under the refresh rate, the first try waits a minute (as the DX add-on).
                            if (t - capUpT < 30.0) probeWait = probeWait * 2.0 > 120.0 ? 120.0 : probeWait * 2.0;
                            else probeWait = 30.0;
                            if (fabs(fpsA - hzA / s.frames) < 0.02 * hzA / s.frames) probeWait = exactProbes >= 2 ? 300.0 : 30.0;
                            else if (fpsA < 0.8 * hzA && probeWait < 60.0) probeWait = 60.0;
                            down = true; capDownSecs = 0; capSwitchT = t;
                            LOGI("BFI Presenter: automatic frame cap: one game frame per strobe cycle (%.0f fps) -- the game held "
                                 "%.0f fps of %.0f, so frames were dropped unevenly", hzA / s.frames, fpsA, hzA);
                        }
                    }
                    else if (t - capSwitchT >= (dupSeen ? std::min(probeWait, 10.0) : probeWait) && !hitchPaused)
                    {
                        down = false; capProbe = true; probeSecs = probeGood = 0; capSwitchT = t;
                    }
                }
                else
                {
                    if (down && fg) LOGI("BFI Presenter: automatic frame cap: Refresh rate (frame generation)");
                    down = capProbe = false; capDownSecs = 0;
                }
                // Learned per game: the cap's state once it has stayed 30 s (a try at Refresh rate that fails isn't a change).
                if (s.learnPerGame && learnMine.frames > 0 && capOn && !capProbe && t - capSwitchT > 30.0 && (down ? 1 : 0) != learnSavedDown)
                {
                    learnSavedDown = down ? 1 : 0;
                    learnMine.down = learnSavedDown;
                    LearnPost(learnMine);
                }
                auto learnFs = [&](double fsMs, double bestMs)
                {
                    if (!s.learnPerGame || learnMine.frames <= 0) return;
                    learnMine.fsMs = fsMs; learnMine.bestMs = bestMs;
                    LearnPost(learnMine);
                };
                sc->autoCapDown.store(down);
                g_status.autoCapDown = down ? 1 : 0;
                g_status.autoCapProbe = capProbe ? 1 : 0;
                g_status.fgActive = fg ? 1 : 0;
                // Frame start timing (AutoCapAtFrameStart): while the automatic frame cap holds the game to one frame per
                // strobe cycle, the game is held in its present -- before it starts the next frame -- and released at
                // the refresh before the lit one. A frame that takes 13 ms then waits 9-12 ms for its flash (P.T.-PC: 25 ms
                // from release to flash). As the DX add-on, start times across the strobe cycle are tried instead,
                // 8 of them, 1 s to settle and 2 s measured each (one that loses frames in its first measured second is
                // left at once): kept is the one with every frame shown and the shortest release -> flash, with 3 ms
                // to spare first. Looked for only when frames wait at least 3 ms for the pick at the usual release
                // (3 s checked first): games that pace themselves on a clock of their own (DriveClub-PC:
                // frames ready 0-1.5 ms before the pick, 6-12 ms from frame to flash) gain nothing and are left as
                // they are, and a start time no quicker than the usual release by 1 ms isn't used either. Only while
                // the game holds the cap; looked for again after 5 s of lost or 6 ms slower frames (at most every
                // 20 s); 2 ms earlier after 3 s of frames repeated with under 1.5 ms to spare. The start time found
                // is kept while the cap tries Refresh rate and comes back down (within 10 minutes).
                {
                    const double hzF = hzA > 0.0 ? hzA : 0.0;
                    const double capFps = hzF > 0.0 ? hzF / s.frames : 0.0;
                    const double cyc = hzF > 0.0 ? s.frames / hzF : 0.0;
                    const bool want = s.autoCapFrameStart && s.autoCap && userCap == 1 && down && !capProbe && !fg && s.enabled &&
                                      s.frames >= 2 && s.pacingMode == 1 && s.pacing && cyc > 0.0 && g_vkSleepLimitUs.load() == 0;
                    double p10 = -1.0;
                    if (secReadyN >= 10) { std::sort(secReady, secReady + secReadyN); p10 = secReady[secReadyN / 10] * 0.001; }
                    const double relMs = secRelN ? secRelSum / secRelN : 0.0;
                    const bool ok = !hitchPaused && fpsA >= 0.98 * capFps && fpsA < 1.05 * capFps;
                    // A game a little slower than the strobe (PCSX2: PS2 NTSC games at 59.94 fps against 60): its frames slide
                    // through the strobe cycle, a repeated flash every ~17 s, and the frame age swings 3-14 ms in between.
                    // No start time holds there (the searches measured each start at another point of the slide), so it is
                    // left at the usual release, with a hint: a display mode at the game's rate x frames per cycle (119.88 Hz).
                    bool drifting = false;
                    // Only seconds without a dropped frame (no gap of 1.5 strobe cycles): a game that just loses a frame now
                    // and then is short of the strobe's rate too, but isn't sliding.
                    const double gapMax = sc->gapMaxUs.exchange(0) * 1e-6;
                    // No frame over 1.15 cycles either: a sliding game's frames are all the same length (16.68 ms at 59.94), while
                    // a game with some slower frames in a second averages under 60 too -- DriveClub-PC read as 59.63 fps
                    // "sliding" with 18-24 ms frames now and then, and no repeated flashes.
                    if (want && ok && gapMax > 0.0 && gapMax < 1.15 * cyc) { fsFpsSum += fpsA; fsFpsN++; }
                    // Kept through the cap's tries at Refresh rate (the game's rate doesn't change with them); reset when
                    // the cap goes back up to Refresh rate for good or the settings rule the timing out.
                    if (!want && !capProbe && !down) { fsFpsSum = 0.0; fsFpsN = 0; }
                    if (fsFpsN >= 30)
                    {
                        const double avg = fsFpsSum / fsFpsN, ratio = capFps > 0.0 ? avg / capFps : 1.0;
                        // Hysteresis: once sliding, it takes 0.9998 to count as in step again (59.95 against 60.00 is 0.99917,
                        // and the measured average went back and forth across 0.9993: "not needed" twice in 30 s).
                        drifting = ratio > 0.99 && ratio < (fsState == 5 ? 0.9998 : 0.9993);
                        if (drifting && !fsDriftLogged)
                        {
                            fsDriftLogged = true;
                            LOGI("BFI Presenter: the game runs at %.2f fps against the strobe's %.2f -- its frames slide through the strobe "
                                 "cycle (a repeated flash about every %.0f s); the frame start is left at the usual release. A display mode "
                                 "of %.2f Hz would match it (e.g. 119.88 Hz for a 59.94 fps game with 2 frames per cycle)",
                                 avg, capFps, 1.0 / std::max(1e-3, capFps - avg), avg * s.frames);
                        }
                        fsFpsSum *= 0.5; fsFpsN /= 2;      // a sliding half-weight window
                    }
                    auto setLead = [&](double lead, bool on) { fsLeadCur = lead; sc->fsLead.store(lead); sc->fsOn.store(on); };
                    // Frames ahead changed while checking or searching: the times measured so far are for the other
                    // setting (shadPS4: a start time measured across the change looked 15 ms better than it was), so the
                    // check starts again.
                    {
                        const int aheadNow = sc->maxAhead.load();
                        if ((fsState == 1 || fsState == 2) && fsAheadSeen != 0 && aheadNow != fsAheadSeen)
                        {
                            LOGI("BFI Presenter: automatic frame cap at the frame start: frames ahead changed to %d -- checking again", aheadNow);
                            fsState = 1; fsSecs = fsBaseN = 0; fsBaseRel = 0.0; fsBaseP10 = 1.0; sc->fsOn.store(false);
                        }
                        fsAheadSeen = (fsState == 1 || fsState == 2) ? aheadNow : 0;
                    }
                    if (want && drifting && fsState != 0 && fsState != 5)
                    {
                        fsState = 5; sc->fsOn.store(false); sc->fsCtl.store(false);
                        learnFs(-3.0, 0.0);
                    }
                    if (want && fsState == 5)
                    {
                        // Left while the game runs slower than the strobe; looked at again if it comes up to the strobe's rate.
                        if (fsFpsN >= 15 && fsFpsSum / fsFpsN >= 0.9998 * capFps) { fsState = 1; fsSecs = fsBaseN = 0; fsBaseRel = 0.0; fsBaseP10 = 1.0; sc->fsCtl.store(true); }
                    }
                    else if (!want)
                    {
                        if (fsState != 0)
                        {
                            fsOffT = t;
                            fsKeptLead = (fsState == 3) ? fsLeadCur : -1.0;
                            if (fsState == 4) fsKeptLead = -2.0;      // not needed: stays so when the cap comes back down
                            if (fsState == 5) fsKeptLead = -3.0;      // sliding: the same
                        }
                        fsState = 0; sc->fsOn.store(false); sc->fsCtl.store(false);
                    }
                    else if (fsState == 0)
                    {
                        sc->fsCtl.store(true);
                        fsSecs = fsBaseN = 0; fsBaseRel = 0.0; fsBaseP10 = 1.0; fsBad = fsTight = 0;
                        if (fsKeptLead > 0.0 && t - fsOffT < 600.0)
                        {
                            setLead(fsKeptLead, true); fsState = 3; fsDoneT = t;
                            LOGI("BFI Presenter: automatic frame cap at the frame start: start time kept from before (released %.1f ms before the flash)",
                                 fsLeadCur * 1000.0);
                        }
                        else if (fsKeptLead == -2.0 && t - fsOffT < 600.0) { fsState = 4; fsDeclT = t; sc->fsCtl.store(false); }
                        else if (fsKeptLead == -3.0 && t - fsOffT < 600.0) { fsState = 5; sc->fsCtl.store(false); }
                        // Learned for this game in an earlier session (LearnPerGame).
                        else if (learnMine.frames > 0 && learnMine.fsMs > 0.0 && learnMine.fsMs < cyc * 1000.0)
                        {
                            setLead(learnMine.fsMs * 0.001, true); fsState = 3; fsDoneT = t;
                            fsBestMs = learnMine.bestMs > 0.0 ? learnMine.bestMs : 1e3;
                            LOGI("BFI Presenter: automatic frame cap at the frame start: start time learned for this game in an earlier session "
                                 "(released %.1f ms before the flash, %.1f ms from release to flash)", fsLeadCur * 1000.0, learnMine.bestMs);
                        }
                        else if (learnMine.frames > 0 && learnMine.fsMs == -2.0)
                        {
                            fsState = 4; fsDeclT = t; sc->fsCtl.store(false);
                            LOGI("BFI Presenter: automatic frame cap at the frame start: not needed for this game (learned in an earlier session; checked again in 5 minutes)");
                        }
                        else if (learnMine.frames > 0 && learnMine.fsMs == -3.0)
                        {
                            fsState = 5; sc->fsCtl.store(false);
                            LOGI("BFI Presenter: automatic frame cap at the frame start: left at the usual release -- this game ran a little slower "
                                 "than the strobe in an earlier session (a display mode at its rate matches it, e.g. 119.88 Hz for 59.94 fps)");
                        }
                        else { fsState = 1; sc->fsOn.store(false); }
                    }
                    else if (fsState == 1)
                    {
                        // The usual release (the refresh before the lit one): how long frames wait for their pick.
                        if (ok && secRelN > 0 && ++fsSecs >= 2)
                        {
                            fsBaseRel += relMs; fsBaseN++;
                            if (p10 >= 0.0) fsBaseP10 = std::min(fsBaseP10, p10);
                        }
                        if (fsBaseN >= 3)
                        {
                            fsBaseRel /= fsBaseN;
                            if (fsBaseP10 < 0.003)
                            {
                                fsState = 4; fsDeclT = t; sc->fsCtl.store(false);
                                learnFs(-2.0, fsBaseRel);
                                LOGI("BFI Presenter: automatic frame cap at the frame start: not needed -- game frames are ready %.1f ms "
                                     "before the pick at the usual release (%.1f ms from release to flash)", fsBaseP10 * 1000.0, fsBaseRel);
                            }
                            else
                            {
                                fsState = 2; fsIdx = 0; fsSecs = 0; fsShown = fsRelN = fsRep = 0; fsRel = 0.0; fsSlack = 1.0;
                                fsN = std::max(4, std::min(16, (int)(cyc / 0.002 + 0.5)));
                                fsStart = 0.002;
                                setLead(fsStart, true);
                                LOGI("BFI Presenter: automatic frame cap at the frame start: frames wait %.1f ms for the pick at the usual "
                                     "release (%.1f ms from release to flash) -- trying %d start times across the strobe cycle (%d s)",
                                     fsBaseP10 * 1000.0, fsBaseRel, fsN, fsN * 3);
                            }
                        }
                    }
                    else if (fsState == 2)
                    {
                        if (!ok) { fsSecs = 0; fsShown = fsRelN = fsRep = 0; fsRel = 0.0; fsSlack = 1.0; }
                        else if (++fsSecs >= 2)
                        {
                            fsShown += secRelN; fsRel += secRelSum; fsRelN += secRelN; fsRep += secRepU;
                            if (p10 >= 0.0) fsSlack = std::min(fsSlack, p10);
                            const bool dropEarly = fsSecs == 2 && secRelN < (int)(0.9 * capFps);
                            if (fsSecs >= 3 || dropEarly)
                            {
                                const double rk = fsRelN ? fsRel / fsRelN : 1e3;
                                const bool full = fsShown >= (int)(2.0 * capFps * 0.97) && fsRep <= 2;
                                fsScore[fsIdx] = !full ? 1e3 + (2.0 * capFps - fsShown) : (fsSlack < 0.003 ? 100.0 + rk : rk);
                                fsRelK[fsIdx] = rk; fsShownK[fsIdx] = fsShown; fsSlackK[fsIdx] = fsSlack;
                                fsIdx++; fsSecs = 0; fsShown = fsRelN = fsRep = 0; fsRel = 0.0; fsSlack = 1.0;
                                if (fsIdx < fsN) setLead(fsStart + fsIdx * cyc / fsN, true);
                                else
                                {
                                    int best = 0;
                                    for (int k = 1; k < fsN; k++) if (fsScore[k] < fsScore[best]) best = k;
                                    char list[400]; int len = 0;
                                    for (int k = 0; k < fsN && len < (int)sizeof(list) - 32; k++)
                                        len += snprintf(list + len, sizeof(list) - len, " %.1f:%d/%.0f/%.1f", (fsStart + k * cyc / fsN) * 1000.0,
                                                        fsShownK[k], fsRelK[k], fsSlackK[k] < 1.0 ? fsSlackK[k] * 1000.0 : -1.0);
                                    fsDoneT = t; fsBad = fsTight = 0;
                                    // A game that times its frames itself (emulators: shadPS4, PCSX2, ICO-PC): its frames are ready about the
                                    // same time before the pick whatever the start time -- releasing it earlier only makes it wait inside its
                                    // own pacing (it reads input on its own schedule), so the quicker release -> flash isn't a real gain.
                                    // Ready times within 30% of the cycle across the start times that showed every frame: not needed.
                                    double rdMin = 1.0, rdMax = -1.0;
                                    int rdN = 0;
                                    for (int k = 0; k < fsN; k++)
                                        if (fsSlackK[k] < 1.0 && fsShownK[k] >= (int)(2.0 * capFps * 0.97))
                                        { rdMin = std::min(rdMin, fsSlackK[k]); rdMax = std::max(rdMax, fsSlackK[k]); rdN++; }
                                    if (rdN >= 6 && rdMax - rdMin < 0.3 * cyc)
                                    {
                                        fsState = 4; fsDeclT = t; sc->fsOn.store(false); sc->fsCtl.store(false);
                                        learnFs(-2.0, fsBaseRel);
                                        LOGI("BFI Presenter: automatic frame cap at the frame start: not needed -- frames are ready %.1f-%.1f ms before "
                                             "the pick at every start time: the game times its frames itself, and releasing it earlier only makes it "
                                             "wait inside (left at the usual release; released ms before the flash:shown/ms/ready ms before the pick --%s)",
                                             rdMin * 1000.0, rdMax * 1000.0, list);
                                    }
                                    else if (fsScore[best] >= 1e3 || fsRelK[best] > fsBaseRel - 1.0)
                                    {
                                        fsState = 4; fsDeclT = t; sc->fsOn.store(false); sc->fsCtl.store(false);
                                        learnFs(-2.0, fsBaseRel);
                                        LOGI("BFI Presenter: automatic frame cap at the frame start: no start time quicker than the usual release "
                                             "(%.1f ms from release to flash) -- left as it was (released ms before the flash:shown/ms/ready ms before the pick --%s)",
                                             fsBaseRel, list);
                                    }
                                    else
                                    {
                                        fsState = 3; fsBestMs = fsRelK[best]; fsBackMs = 0.0;
                                        setLead(fsStart + best * cyc / fsN, true);
                                        learnFs(fsLeadCur * 1000.0, fsBestMs);
                                        LOGI("BFI Presenter: automatic frame cap at the frame start lined up with the flash: released %.1f ms "
                                             "before it, %.1f ms from release to flash against %.1f ms at the usual release, %d of %.0f frames shown "
                                             "(released ms before the flash:shown/ms/ready ms before the pick --%s)",
                                             fsLeadCur * 1000.0, fsBestMs, fsBaseRel, fsShownK[best], 2.0 * capFps, list);
                                    }
                                }
                            }
                        }
                    }
                    else if (fsState == 3)
                    {
                        // The steps back below don't count as slower.
                        fsBad = (ok && (secRelN < (int)(0.9 * capFps) || (secRelN > 0 && relMs > fsBestMs + fsBackMs + 6.0))) ? fsBad + 1 : 0;
                        // Frames repeating with little to spare (the scene got heavier): 2 ms earlier when 3 of the last 5
                        // seconds had 2 or more repeats with under 6 ms to spare (the 10th percentile: the few frames that
                        // miss are below it), at most 8 ms earlier than the start time found (DX 1.0.44: under 1.5 ms, 3 s in
                        // a row never fired in Stray or Kena; with this, 1.6-1.7 repeats a second fell to 0.5 for 2 ms).
                        const bool tight = ok && secRepU >= 2 && p10 >= 0.0 && p10 < 0.006;
                        fsTight = ((fsTight << 1) | (tight ? 1 : 0)) & 0x1F;
                        int nTight = 0; for (int k = 0; k < 5; k++) nTight += (fsTight >> k) & 1;
                        if (nTight >= 3 && fsBackMs < 7.9)
                        {
                            fsTight = 0;
                            fsBackMs += 2.0;
                            setLead(fsLeadCur + 0.002, true);
                            learnFs(fsLeadCur * 1000.0, fsBestMs);
                            LOGI("BFI Presenter: automatic frame cap at the frame start: frames repeated with %.1f ms to spare before their "
                                 "flash -- 2 ms earlier (%.0f ms earlier than the start time found)", p10 * 1000.0, fsBackMs);
                        }
                        if (fsBad >= 5 && t - fsDoneT > 20.0) { fsState = 1; fsSecs = fsBaseN = 0; fsBaseRel = 0.0; fsBaseP10 = 1.0; sc->fsOn.store(false);
                            LOGI("BFI Presenter: automatic frame cap at the frame start: frames lost or slower for 5 s -- looking again"); }
                    }
                    else if (fsState == 4)
                    {
                        // Not needed / no gain: checked again after 5 minutes.
                        if (t - fsDeclT > 300.0) { fsState = 1; fsSecs = fsBaseN = 0; fsBaseRel = 0.0; fsBaseP10 = 1.0; sc->fsCtl.store(true); sc->fsOn.store(false); }
                    }
                    g_status.fsState = fsState;
                    g_status.fsLeadMs = sc->fsOn.load() ? fsLeadCur * 1000.0 : 0.0;
                }
                secRelN = secReadyN = 0; secRelSum = 0.0;
            }
            secFrameRepeats = secFrameSkips = secReused = 0;
            secPicRepeats = secIpBetween = 0;
            secRepU = secSkipU = 0;
            secStart = t; secPresents = 0; secLate = 0; ageSum = 0.0;
        }
        if (logf)
        {
            int lrSt; double lrE, lrM;
            {
                std::lock_guard<std::mutex> l(g_cfgLock);
                lrSt = g_status.lrState; lrE = g_status.lrEst; lrM = g_status.lrMargin;
            }
            fprintf(logf, "%.3f,%llu,%u,%llu,%.3f,%.3f,%d,%d,%d,%.2f,%.2f,%d,%d,%d,%d,%d,%.3f,%.3f,%.3f,%.3f,%.3f,%d,%d,%.0f,%.1f,%.1f,%d,%.3f,%.3f,%.3f,%d,%d,%.3f,%.3f,%.3f,%.3f,%.3f,%d,%d,%d,%.4f,%.1f,%d,%d,%.3f,%.1f,%d\n",
                    t * 1000.0, (unsigned long long)presents, c.slot, (unsigned long long)pickId, (t - pickTime) * 1000.0,
                    (t - lastT) * 1000.0, s.enabled, s.method, s.frames, s.gain, s.dfloor, s.rolloff, s.pacingMode, s.gameCap,
                    sc->maxAhead.load(), vblank ? 1 : 0, (tVb - tLoop0) * 1000.0, (tAcq - tVb) * 1000.0, (tFence - tAcq) * 1000.0,
                    (tSub - tFence) * 1000.0, (tPres - tSub) * 1000.0, reuse ? 1 : 0, hitchPaused ? 1 : 0, c.ceilLin * 80.0f,
                    litAvg, rawAvg, lrSt, sc->lrLead.load() * 1000.0, lrE, lrM, qa ? (primeIter ? 2 : qaPrimed ? 1 : 0) : -1, s.smoothCatchUp,
                    relFlashMs, pickReadyMs, c.warp != 0.0f ? warpAhead : 0.0, tsPassMs, tsDrawMs, tsDrawWarped,
                    ipOn ? (ipCycle ? 2 : 1) : half.back > 0.0 ? (ipCycle ? 4 : 3) : (s.warpInterp ? 0 : -3), cycPicRep, ipOn ? ipP : -1.0,
                    g_status.gpuLoad, g_status.gpuStalls, qaSetting == 2 ? (qaAuto ? 1 : 0) : -1, tsCrtMs,
                    g_shared.gameCap == 6 && !g_status.fgActive ? (g_autoFps.load() > 0.0f ? (double)g_autoFps.load() : (double)g_shared.capFps) : 0.0, g_autoFps.load() > 0.0f ? 1 : 0);   // 1.0.74: the frame rate cap's rate in use; automatic   // ip (1.0.53): 2 drawn between two frames, 1 a frame as rendered, 0 not behind, -3 off
            tsPassMs = tsDrawMs = tsCrtMs = -1.0;
            if ((presents % 120) == 0) fflush(logf);
        }
        lastT = pairIter ? lastT + 1.0 / (vb.modeHz > 1.0 ? vb.modeHz : 120.0) : t;
        if (pickId != lastShownId)
        {
            lastNewFrameT = t;
            if (pickPresentId)
            {
                std::lock_guard<std::mutex> l(sc->presIdLock);
                if (pickPresentId > sc->shownPresentId.load()) sc->shownPresentId.store(pickPresentId);
            }
            sc->presIdCv.notify_all();
        }
        lastShown = pick;
        lastShownId = pickId;
    }

    // drain and release
    {
        std::lock_guard<std::recursive_mutex> l(d->qlock);
        d->QueueWaitIdle(d->queue);
    }
    if (d->rtQueue)
    {
        std::lock_guard<std::mutex> l(d->rtLock);
        d->QueueWaitIdle(d->rtQueue);
    }
    if (logf) fclose(logf);
    DestroyPresenterRes(d, R);
    vb.Release();
    {
        std::lock_guard<std::mutex> l(g_cfgLock);
        g_status.running = 0;
    }
    sc->running.store(false);
    sc->tickCv.notify_all();
    sc->presIdCv.notify_all();
    LOGI("BFI Presenter: presenter stopped after %llu refreshes", (unsigned long long)presents);
}

// ---------------------------------------------------------------- just-in-time release
// Times each game frame from its release to its copy finishing on the GPU and
// turns that into the release lead once a second (95th percentile of the last
// 128 frames + a margin that widens after misses). The copy fence is polled
// under the stage lock, as the game resets it under that lock.
static void LrWatchThread(Swapchain *sc)
{
    DeviceData *d = sc->d;
    VkDevice dev = d->device;
    uint64_t next = sc->lrStaged.load() + 1;
    double builds[128] = {}, sorted[128];
    int nb = 0, wb = 0, state = 0, misses = 0, frames = 0, clean = 0, good = 0;
    int limitMissSecs = 0, limitMisses = 0, limitFitSecs = 0, limitTrips = 0; bool limitOff = false;   // just-in-time release switched off at its limit
    double margin = sc->lrBaseMs.load() * 0.001, est = 0.0, secT = Now(), lastWindow = 0.0, graceUntil = 0.0;
    bool wasAllowed = false;
    while (sc->lrRun.load())
    {
        const uint64_t staged = sc->lrStaged.load();
        if (staged < next)
        {
            std::unique_lock<std::mutex> lk(sc->lrMx);
            sc->lrCv.wait_for(lk, std::chrono::milliseconds(50));
        }
        else
        {
            if (staged > next + kLr / 2) next = staged;
            const uint64_t id = next++;
            const int k = (int)(id % kLr);
            const int slot = sc->lrSlot[k];
            double fin = -1.0;
            const double w0 = Now();
            while (sc->lrRun.load() && Now() - w0 < 0.1)
            {
                bool gone = false, done = false;
                {
                    std::lock_guard<std::mutex> l(sc->lock);
                    if (slot < 0 || slot >= (int)kStage || sc->stageId[slot] != id) gone = true;
                    else done = sc->copyDone[slot] || (sc->copySubmitted[slot] && d->GetFenceStatus(dev, sc->copyFence[slot]) == VK_SUCCESS);
                }
                if (gone) break;
                if (done) { fin = Now(); sc->gDoneT[id % kLr] = fin; sc->gDoneId[id % kLr] = id; break; }
                SleepShort(0.00025);
            }
            if (fin > 0.0 && sc->lrRelId[k] == id)
            {
                const double b = fin - sc->lrRelT[k];
                if (b > 0.0 && b < 0.1) { builds[wb] = b; wb = (wb + 1) % 128; if (nb < 128) nb++; }
                if (sc->lrDeadline[k] > 0.0) { frames++; if (fin > sc->lrDeadline[k]) misses++; }
            }
        }
        const double now = Now();
        if (now - secT < 1.0) continue;
        secT = now;
        const bool allowed = sc->lrAllowed.load();
        const double window = sc->lrWindow.load(), base = sc->lrBaseMs.load() * 0.001;
        const bool capMode = window > 1.5 * sc->period.load();      // Half / Quarter cap
        if (std::fabs(window - lastWindow) > 1e-4) { lastWindow = window; graceUntil = now + 5.0; if (state != 0) { state = 0; nb = wb = 0; margin = base; } }
        // A few seconds after the cap changes (the automatic frame cap stepping down or trying Refresh rate) the game
        // is still settling: frames missed then don't count. They switched just-in-time release off for good within
        // 2-3 s of each change (P.T.-PC: 3 of 57 and 9 of 60 missed, then every frame on time with 9-12 ms to spare).
        if (allowed && !wasAllowed) graceUntil = now + 5.0;
        wasAllowed = allowed;
        if (now < graceUntil) misses = 0;
        if (margin < base) margin = base;
        if (nb >= 30)
        {
            memcpy(sorted, builds, nb * sizeof(double));
            std::sort(sorted, sorted + nb);
            est = sorted[std::min(nb - 1, (int)(nb * 0.95))];
        }
        const int prev = state;
        if (!allowed) { state = 0; nb = wb = 0; margin = base; clean = good = 0; lastWindow = 0.0; }
        else if (state == 0) { state = 1; nb = wb = 0; }
        else if (state == 1) { if (nb >= 60) state = (est + margin < window - 0.002) ? 2 : 3; }
        else
        {
            if (misses >= 2)
            {
                const double m0 = margin;
                margin = std::min(margin + 0.001, base + 0.003); clean = 0;
                if (margin > m0)
                    LOGI("BFI Presenter: just-in-time release: %d of %d frames missed their refresh -- margin widened to %.1f ms",
                         misses, frames, margin * 1000.0);
            }
            else if (misses == 0) { if (++clean >= 5 && margin > base) { margin = std::max(base, margin - 0.0005); clean = 0; } }
            else clean = 0;
            if (state == 2) { if (est + margin > window - 0.001) { state = 3; good = 0; } }
            else { good = (est + margin < window - 0.002) ? good + 1 : 0; if (good >= 3) { state = 2; good = 0; } }
        }
        if (state != prev && !limitOff && state == 2)
            LOGI("BFI Presenter: just-in-time release active -- frames finish %.1f ms after release (95th percentile, frames queued ahead included), released %.1f ms "
                 "before the refresh that shows them (cap interval %.1f ms)", est * 1000.0, (est + margin) * 1000.0, window * 1000.0);
        else if (state != prev && !limitOff && state == 3)
            LOGI("BFI Presenter: just-in-time release at its limit -- frames finish %.1f ms after release (frames queued ahead included), close to the %.1f ms cap interval; %s",
                 est * 1000.0, window * 1000.0, capMode ? "released as early as the cap allows" : "released at the refresh as before");
        // At its limit: at the Half / Quarter cap every frame still targets a
        // lit refresh, released as early as the cap allows; at the Refresh cap
        // the earliest release is the vblank, i.e. the normal behaviour.
        double lead = 0.0;
        if (state == 2) lead = est + margin;
        // ... unless frames still miss their lit refresh that way: then
        // release at the refresh, as with just-in-time release off (a game
        // tested showed repeat-then-skip at the limit and was even
        // without it). It stays off until game frames have fitted the
        // interval for 30 seconds -- switching straight back on brought the
        // repeats back within a second -- and for the session once that has
        // happened twice.
        if (state == 3 && capMode && !limitOff)
        {
            // Misses counted over 20-second windows: the repeat-then-skip
            // hiccups come a few a minute, rarely in consecutive seconds.
            limitMisses += misses;
            if (++limitMissSecs >= 20) { limitMissSecs = 0; limitMisses = 0; }
            if (limitMisses >= 3)
            {
                limitOff = true; limitMisses = 0; limitMissSecs = 0; limitFitSecs = 0; limitTrips++;
                LOGI("BFI Presenter: just-in-time release off -- at its limit frames still missed their lit refresh; "
                     "released at the refresh, as with it off, %s",
                     limitTrips >= 2 ? "for the rest of this session" : "until game frames fit the interval for 30 s");
            }
        }
        else if (limitOff && limitTrips < 2)
        {
            limitFitSecs = (state != 0 && est + margin < window - 0.002) ? limitFitSecs + 1 : 0;
            if (limitFitSecs >= 30)
            {
                limitOff = false; limitFitSecs = 0;
                LOGI("BFI Presenter: just-in-time release back on -- frames finish %.1f ms after release", est * 1000.0);
            }
        }
        if (!allowed) { limitOff = false; limitTrips = 0; limitMisses = limitMissSecs = limitFitSecs = 0; }
        if (state == 3 && capMode && !limitOff) lead = window - 0.001;
        if (limitOff) lead = 0.0;
        sc->lrLead.store(lead);
        {
            std::lock_guard<std::mutex> l(g_cfgLock);
            g_status.lrState = state;
            g_status.lrEst = est * 1000.0;
            g_status.lrMargin = margin * 1000.0;
            g_status.lrMisses = misses;
        }
        misses = frames = 0;
    }
    sc->lrLead.store(0.0);
}

// Record when the game is let go for its next frame (the watcher times it).
static void LrRecordRelease(Swapchain *sc, double deadline)
{
    const uint64_t id = sc->frameId + 1;
    const int k = (int)(id % kLr);
    sc->lrRelT[k] = Now();
    sc->lrDeadline[k] = deadline;
    sc->lrRelId[k] = id;
}

// Wait for the presenter's next tick (vblank); returns the tick count.
static uint64_t WaitTick(Swapchain *sc, uint64_t after, double waitStart)
{
    uint64_t now = sc->ticks.load();
    std::unique_lock<std::mutex> l(sc->tickLock);
    while (now <= after && Now() - waitStart < 0.25 && sc->running.load())
    {
        sc->tickCv.wait_for(l, std::chrono::milliseconds(20));
        now = sc->ticks.load();
    }
    return now;
}

// Half / Quarter cap, just in time: each game frame targets a lit refresh (per
// refreshes after the previous frame's) and is released at that refresh's
// vblank minus the measured build time and margin (DX12 add-on v0.75/v0.76).
static bool CapWaitJit(Swapchain *sc, uint64_t per, int frames, double lead)
{
    const double period = sc->period.load();
    uint64_t c = 0; int sl = 0; double tT = 0.0;
    for (int i = 0; i < 4; i++)
    {
        c = sc->ticks.load(); sl = sc->tickSlot.load(); tT = sc->tickT.load();
        if (sc->ticks.load() == c) break;
    }
    if (c == 0 || tT <= 0.0) return false;
    auto timeOf = [&](uint64_t x) { return tT + (double)(int64_t)(x - c) * period; };
    const double now = Now();
    uint64_t want = sc->jitTarget ? sc->jitTarget + per : 0;
    if (want == 0 || want <= c || want > c + 2 * per || timeOf(want) <= now)
    {
        uint64_t k = 1;
        for (; k < 4 * per + (uint64_t)frames; k++)
            if ((sl + (int)k) % frames == 0 && timeOf(c + k) - lead >= now - 0.0005) break;
        want = c + k;
    }
    sc->jitTarget = want;
    const double vbT = timeOf(want), rel = vbT - lead;
    bool held = false;
    if (rel > now && rel - now < (double)(per + 1) * period) { SleepUntil(rel); held = true; }
    LrRecordRelease(sc, held ? vbT + 0.0005 : 0.0);
    return true;
}

// Frame cap: release the game every 1, 2 or 4 refreshes, counted against the
// presenter's refreshes so it stays in step with the strobe.
static void CapWait(Swapchain *sc, uint64_t per)
{
    const double waitStart = Now();
    // Automatic frame cap, frame start timing: the game is released a set time before the lit refresh, the time
    // found by trying start times across the strobe cycle (the presenter's per-second block).
    if (per >= 2 && sc->fsOn.load())
    {
        const int fr = sc->strobeFrames.load();
        if (fr >= 2 && per % (uint64_t)fr == 0 && CapWaitJit(sc, per, fr, sc->fsLead.load()))
        {
            sc->capWaitUs.fetch_add((long long)((Now() - waitStart) * 1e6));
            sc->capWaits.fetch_add(1);
            return;
        }
    }
    if (per >= 2 && sc->lrAllowed.load())
    {
        const int fr = sc->strobeFrames.load();
        const double lead = sc->lrLead.load();
        if (fr >= 2 && per % (uint64_t)fr == 0 && lead > 0.0 && CapWaitJit(sc, per, fr, lead))
        {
            sc->capWaitUs.fetch_add((long long)((Now() - waitStart) * 1e6));
            sc->capWaits.fetch_add(1);
            return;
        }
    }
    uint64_t now = sc->ticks.load();
    if (sc->nextTick == 0 || sc->nextTick > now + per) sc->nextTick = now;
    const bool onTime = now <= sc->nextTick;
    while (now < sc->nextTick && Now() - waitStart < 0.25 && sc->running.load())
        now = WaitTick(sc, now, waitStart);
    const int frames = sc->strobeFrames.load();
    if (onTime && (int)per == frames && frames >= 2)
    {
        // Release at the refresh before the lit one, so the frame can make it
        // (DX12 add-on v0.69): released at the lit refresh's own vblank it was
        // shown a whole cycle later.
        const uint64_t limit = now + per - 1;
        while (sc->tickSlot.load() != frames - 1 && now < limit && Now() - waitStart < 0.25 && sc->running.load())
            now = WaitTick(sc, now, waitStart);
        sc->nextTick = now + per;
    }
    else
        sc->nextTick = (now >= sc->nextTick + per ? now : sc->nextTick) + per;
    if (per >= 2 && sc->lrAllowed.load()) LrRecordRelease(sc, 0.0);     // measuring / paused: released as before
    if (per == 1 && sc->lrAllowed.load())
    {
        // Later release: hold the game until just in time for the pick at the
        // next vblank, so the frame it renders reads its input later.
        const double lead = sc->lrLead.load(), period = sc->period.load();
        const double pickVb = sc->tickT.load() + period, target = pickVb - lead, t0 = Now();
        bool held = false;
        if (lead > 0.0 && target > t0 && target - t0 < period) { SleepUntil(target); held = true; }
        LrRecordRelease(sc, held ? pickVb + 0.0005 : 0.0);
    }
    sc->capWaitUs.fetch_add((long long)((Now() - waitStart) * 1e6));
    sc->capWaits.fetch_add(1);
}

// The visible windows above the game's window on its monitor (EnumWindows
// walks top to bottom), logged when the presenter sees presentation slow
// down: one covering the game (a launcher's splash screen) can make Windows
// stop flipping the presenter's images straight to the display.
#ifdef _WIN32
typedef HRESULT(WINAPI *PFN_DwmGetWindowAttribute)(HWND, DWORD, PVOID, DWORD);
struct CoverCtx
{
    HWND game;
    RECT mon;
    DWORD pid;
    PFN_DwmGetWindowAttribute dwmGet;
    bool reached;
    int n;
    std::string list;
};
static BOOL CALLBACK CoverEnum(HWND h, LPARAM lp)
{
    CoverCtx *c = (CoverCtx *)lp;
    if (h == c->game) { c->reached = true; return FALSE; }
    if (!IsWindowVisible(h) || IsIconic(h)) return TRUE;
    if (c->dwmGet)
    {
        DWORD cloaked = 0;
        if (SUCCEEDED(c->dwmGet(h, 14 /* DWMWA_CLOAKED */, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;
    }
    RECT r, x;
    if (!GetWindowRect(h, &r) || !IntersectRect(&x, &r, &c->mon)) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    char cls[64] = {}, title[48] = {}, exe[MAX_PATH] = "this game";
    GetClassNameA(h, cls, sizeof(cls));
    GetWindowTextA(h, title, sizeof(title));
    if (pid != c->pid)
    {
        strcpy(exe, "?");
        if (HANDLE ph = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))
        {
            char path[MAX_PATH] = {};
            DWORD len = MAX_PATH;
            if (QueryFullProcessImageNameA(ph, 0, path, &len))
            {
                const char *bn = strrchr(path, '\\');
                snprintf(exe, sizeof(exe), "%s", bn ? bn + 1 : path);
            }
            CloseHandle(ph);
        }
    }
    const LONG ex = GetWindowLongA(h, GWL_EXSTYLE);
    char b[400];
    snprintf(b, sizeof(b), "%s[%s \"%s\" %s, %ldx%ld at %ld,%ld%s%s%s]", c->n ? " " : "", cls, title, exe, r.right - r.left, r.bottom - r.top,
             r.left, r.top, (ex & WS_EX_TOPMOST) ? ", topmost" : "", (ex & WS_EX_LAYERED) ? ", layered" : "",
             (ex & WS_EX_TRANSPARENT) ? ", click-through" : "");
    if (c->list.size() < 1500) c->list += b;
    c->n++;
    return TRUE;
}
#endif
static void WinWatchThread(Swapchain *sc)
{
#ifdef _WIN32
    HMODULE dwm = LoadLibraryA("dwmapi.dll");
    PFN_DwmGetWindowAttribute dwmGet = dwm ? (PFN_DwmGetWindowAttribute)(void *)GetProcAddress(dwm, "DwmGetWindowAttribute") : nullptr;
    int learnTicks = 0;
    while (sc->winRun.load())
    {
        for (int i = 0; i < 10 && sc->winRun.load(); i++) SleepShort(0.05);
        if (!sc->winRun.load()) break;
        // Learned per game: written and read here, every 2 s.
        if (++learnTicks % 4 == 0)
        {
            bool on;
            { std::lock_guard<std::mutex> l(g_cfgLock); on = g_shared.learnPerGame && g_shared.autoCap; }
            if (on)
            {
                const std::string path = g_outDir + "BFIPresenter_learned.ini";
                // " (Vulkan)": the DX add-on keeps a different kind of start time, in the same file when a game has both.
                LearnTick(path.c_str(), (g_exeName + " (Vulkan)").c_str(), sc->hwnd ? GetAncestor((HWND)sc->hwnd, GA_ROOT) : nullptr);
            }
        }
        g_sysCheck.Tick(sc->hwnd ? GetAncestor((HWND)sc->hwnd, GA_ROOT) : nullptr,
                        [](int lvl, const char *m) { if (lvl) LOGW("BFI Presenter: %s", m); else LOGI("BFI Presenter: %s", m); });
        g_gpuLoad.Tick([](int lvl, const char *m) { if (lvl) LOGW("BFI Presenter: %s", m); else LOGI("BFI Presenter: %s", m); });
        if (!sc->winDumpReq.exchange(false)) continue;
        HWND game = sc->hwnd ? GetAncestor((HWND)sc->hwnd, GA_ROOT) : nullptr;
        if (!game) continue;
        CoverCtx c = {};
        c.game = game;
        c.pid = GetCurrentProcessId();
        c.dwmGet = dwmGet;
        MONITORINFO mi = { sizeof(mi) };
        if (!GetMonitorInfoA(MonitorFromWindow(game, MONITOR_DEFAULTTONEAREST), &mi)) continue;
        c.mon = mi.rcMonitor;
        EnumWindows(CoverEnum, (LPARAM)&c);
        LOGI("BFI Presenter: windows over the game: %s%s", c.n ? c.list.c_str() : "none",
             c.reached ? "" : " (game window not found in the list)");
    }
    if (dwm) FreeLibrary(dwm);
#else
    (void)sc;
#endif
}

static void StartPresenter(Swapchain *sc)
{
    if (sc->running.load() || sc->failed.load()) return;
    sc->stopReq.store(false);
    sc->running.store(true);
    sc->thread = std::thread(PresenterThread, sc);
    if (!sc->lrThread.joinable())
    {
        sc->lrRun.store(true);
        sc->lrThread = std::thread(LrWatchThread, sc);
    }
    if (!sc->winThread.joinable())
    {
        sc->winRun.store(true);
        sc->winThread = std::thread(WinWatchThread, sc);
    }
}
static void StopPresenter(Swapchain *sc)
{
    if (sc->lrThread.joinable())
    {
        sc->lrRun.store(false);
        sc->lrCv.notify_all();
        sc->lrThread.join();
    }
    if (sc->winThread.joinable())
    {
        sc->winRun.store(false);
        sc->winThread.join();
    }
    sc->lrLead.store(0.0);
    sc->lrAllowed.store(false);
    sc->stopReq.store(true);
    if (sc->thread.joinable()) { sc->thread.join(); cost::Stop(); }   // its settings back, frames counted anew
    sc->running.store(false);
}

// ---------------------------------------------------------------- game side
static CopyCmds *GetCopyCmds(Swapchain *sc, uint32_t family)
{
    DeviceData *d = sc->d;
    auto it = sc->copyCmds.find(family);
    if (it != sc->copyCmds.end()) return &it->second;
    CopyCmds cc;
    VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = family;
    if (d->CreateCommandPool(d->device, &pci, nullptr, &cc.pool) != VK_SUCCESS) return nullptr;
    VkCommandBufferAllocateInfo cai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    cai.commandPool = cc.pool;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = kStage;
    if (d->AllocateCommandBuffers(d->device, &cai, cc.cmd) != VK_SUCCESS)
    {
        d->DestroyCommandPool(d->device, cc.pool, nullptr);
        return nullptr;
    }
    for (uint32_t i = 0; i < kStage; i++)
        if (d->setLoaderData) d->setLoaderData(d->device, cc.cmd[i]);
    return &(sc->copyCmds[family] = cc);
}

static bool IsOurQueue(DeviceData *d, VkQueue q) { return q == d->queue; }

// Waits on the given semaphores without doing anything else (used when a
// present can't be carried out, so the game's semaphores are still consumed).
static void ConsumeWaits(DeviceData *d, VkQueue queue, uint32_t n, const VkSemaphore *waits)
{
    if (!n) return;
    std::vector<VkPipelineStageFlags> st(n, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.waitSemaphoreCount = n;
    si.pWaitSemaphores = waits;
    si.pWaitDstStageMask = st.data();
    std::unique_lock<std::recursive_mutex> l(d->qlock, std::defer_lock);
    if (IsOurQueue(d, queue)) l.lock();
    d->QueueSubmit(queue, 1, &si, VK_NULL_HANDLE);
}

// One game frame: copy the presented stand-in image into a free staging slot
// (after the game's rendering, via its semaphores), then hold the game to the
// frames-ahead limit and the frame cap.
// ---------------------------------------------------------------------------------------------------------
// Frame warp with the game's own motion, Vulkan (as the DX add-on's gmo / ngx namespaces, 1.0.44): where a Vulkan game
// hands DLSS (NGX) its motion vectors and depth, they are copied on the game's command buffer at its DLSS call, and at
// its present turned into a motion texture for the frame being staged (shaders/gameflow.comp), on the game's queue.
// The presenter's BFI shader then moves each part of the picture by its own motion (bfi_shade.glsl, WarpShiftGame).
// DLSS's Vulkan entry points in _nvngx.dll (and a nvngx.dll in the game's folder) are hooked; Streamline calls them
// too, so games that go through Streamline are covered as well. 64-bit only.
namespace gvk
{
#ifdef _WIN64
typedef int (*PFN_Create)(VkCommandBuffer cb, int feature, void *params, void **out);
typedef int (*PFN_Create1)(VkDevice dv, VkCommandBuffer cb, int feature, void *params, void **out);
typedef int (*PFN_Eval)(VkCommandBuffer cb, const void *h, const void *params, void *cbk);
typedef int (*PFN_Get)(const void *self, const char *name, void *out);
// NVSDK_NGX_Resource_VK: the image view info (view, image, subresource range, format, width, height), its type and
// whether it is written.
struct ResVk { VkImageView view; VkImage image; VkImageSubresourceRange range; VkFormat format; unsigned w, h; int type; uint8_t rw; };
static_assert(offsetof(ResVk, format) == 36 && offsetof(ResVk, w) == 40 && offsetof(ResVk, type) == 48, "NVSDK_NGX_Resource_VK layout");
static const int kSuccess = 1;                         // NVSDK_NGX_Result_Success
enum { kSR = 1, kRR = 13 };                            // NVSDK_NGX_Feature_SuperSampling, _RayReconstruction
enum { kMVLowRes = 1 << 1, kDepthInverted = 1 << 3 };  // NVSDK_NGX_DLSS_Feature_Flags
static PFN_Create o_Create[2] = {}; static PFN_Create1 o_Create1[2] = {}; static PFN_Eval o_Eval[2] = {}, o_EvalC[2] = {};
static std::mutex lk;
struct Feat { int feature, flags; unsigned w, h, ow = 0, oh = 0; };
static std::map<uintptr_t, Feat> feats;                // by handle address (as DX)
static bool tried[2] = {}, hooked = false;
static thread_local int inside = 0;
// The parameter object (as DX): MSVC's order has Get(void**) at slot 8 and Get(float*) at 14; declaration order 15 and 9.
static int slotPtr = 0, slotF = 0;
static uint32_t nEval = 0, nUsed = 0, nNoMv = 0, nOther = 0, nBad = 0, nSide = 0;
// The main view: games can upscale more than one view a frame (e.g. a small second view as well); only the largest
// is used, so the warp never mixes two views' motion and the copies never change size from call to call.
static uint64_t mainArea = 0; static double mainSeen = -1.0; static uint32_t mainW = 0, mainH = 0;
static double winT = 0.0; static int reports = 0;

static bool Readable(const void *p, size_t n)
{
    if (!p || (uintptr_t)p < 0x10000) return false;
    MEMORY_BASIC_INFORMATION mi = {};
    if (!VirtualQuery(p, &mi, sizeof(mi)) || mi.State != MEM_COMMIT) return false;
    if (mi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    return (const BYTE *)p + n <= (const BYTE *)mi.BaseAddress + mi.RegionSize;
}
static inline bool Plaus(const void *p) { const uintptr_t u = (uintptr_t)p; return u >= 0x10000 && u < 0x7FFFFFFF0000ull && !(u & 7); }
static int Get(const void *p, int slot, const char *name, void *out) { return ((PFN_Get)(*(void ***)p)[slot])(p, name, out); }
static bool GetU(const void *p, const char *name, unsigned &v)
{
    uint64_t x = 0;
    if (Get(p, 11, name, &x) != kSuccess && Get(p, 12, name, &x) != kSuccess) return false;
    v = (unsigned)x; return true;
}
static bool IsDepthFmt(VkFormat f) { return f == VK_FORMAT_D16_UNORM || f == VK_FORMAT_X8_D24_UNORM_PACK32 || f == VK_FORMAT_D32_SFLOAT ||
                                            f == VK_FORMAT_D16_UNORM_S8_UINT || f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_D32_SFLOAT_S8_UINT; }
static bool HasStencil(VkFormat f) { return f == VK_FORMAT_D16_UNORM_S8_UINT || f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_D32_SFLOAT_S8_UINT; }
static bool ResOk(const ResVk *r, bool deep)
{
    if (!Plaus(r) || (deep && !Readable(r, sizeof(ResVk)))) return false;
    return r->type == 0 && r->image && r->w >= 8 && r->h >= 8 && r->w <= 16384 && r->h <= 16384 && (int)r->format > 0 && (int)r->format < 200;
}
static const ResVk *GetRes(const void *p, const char *name, const char *enc)
{
    uint64_t v = 0;
    if (Get(p, slotPtr, name, &v) == kSuccess && v) return (const ResVk *)(uintptr_t)v;
    v = 0;
    if (enc && Get(p, slotPtr, enc, &v) == kSuccess && v) return (const ResVk *)(uintptr_t)v;
    return nullptr;
}
static bool Layout(const void *p)
{
    if (slotPtr) return slotPtr > 0;
    const int tryPtr[2] = { 8, 15 };
    for (int i = 0; i < 2 && !slotPtr; i++)
        for (const char *nm : { "MotionVectors", "#\x27" })
        {
            uint64_t v = 0;
            if (Get(p, tryPtr[i], nm, &v) == kSuccess && v && ResOk((const ResVk *)(uintptr_t)v, true))
            { slotPtr = tryPtr[i]; slotF = tryPtr[i] == 8 ? 14 : 9; break; }
        }
    if (!slotPtr)
    {
        slotPtr = -1;
        LOGW("BFI Presenter: frame warp, the game's own motion: DLSS's (Vulkan) parameter object isn't laid out as expected -- its calls are left alone");
        return false;
    }
    LOGI("BFI Presenter: frame warp, the game's own motion: DLSS (Vulkan) parameters read in %s order", slotPtr == 8 ? "MSVC's" : "declaration");
    return true;
}

struct Img { VkImage img = VK_NULL_HANDLE; VkDeviceMemory mem = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; VkFormat fmt = VK_FORMAT_UNDEFINED;
             uint32_t w = 0, h = 0; };
struct Entry { Img mv, dp; bool hasDepth = false, reset = false, depthRev = false; float mvScale[2] = {}, mvMap[4] = {}, dMap[4] = {}; };
static const int kRing = 3;
static Entry ring[kRing];
static uint64_t seq = 0;
static int pend[2] = {}, pendN = 0, latest = -1;
static DeviceData *ringDev = nullptr;
struct Retired { Img i; double t; };
static std::vector<Retired> retired;
static uint64_t fgSeqSeen = 0; static int fgIdx = 0;
// the motion pass, created on first use
static VkDescriptorSetLayout dsl = VK_NULL_HANDLE; static VkPipelineLayout pl = VK_NULL_HANDLE; static VkShaderModule cs = VK_NULL_HANDLE;
static VkPipeline pso = VK_NULL_HANDLE; static VkSampler nearest = VK_NULL_HANDLE; static VkDescriptorPool pool = VK_NULL_HANDLE;
static VkDescriptorSet sets[kRing][kStage] = {};
static VkImageView setMv[kRing][kStage] = {}, setDp[kRing][kStage] = {}, setOut[kRing][kStage] = {};
static bool gpuFailed = false;
static std::atomic<int> state{0};                      // 0 none seen, 1 vectors and depth, 2 vectors only (the panel)
struct GPush { float outTexel[2], mvScale[2], mvMap[4], dMap[4]; uint32_t flags; float mvInvalid, perRendered, prevOk, dilAhead, pad0; };
static VkImageView setPv[kRing][kStage] = {};
static VkImageView setHa[kRing][kStage] = {}, setHb[kRing][kStage] = {};   // 1.0.60: the HUD capture's copies (bindings 4, 5)
// Letterboxed cutscenes (as DX, ep3): DLSS's output smaller than the screen, wider than tall against it. Only a letterbox
// that follows full-screen output in this session counts, and one that lasts over 10 minutes is play.
static std::atomic<uint32_t> screenW{0}, screenH{0};
static std::atomic<bool> lbOn{false}, lbFullSeen{false};
static std::atomic<double> lbT{0.0}, lbStartT{0.0};
static void NoteLetterbox(bool lb, unsigned w, unsigned h, unsigned fw, unsigned fh)
{
    const bool was = lbOn.exchange(lb);
    if (lb) lbT = Now();
    else lbFullSeen = true;
    if (lb && !was) lbStartT = Now();
    static int logged = 0;
    if (lb != was && logged++ < 40)
    {
        if (lb) LOGI("BFI Presenter: frame warp: letterboxed cutscene (DLSS (Vulkan) output %ux%u of %ux%u)", w, h, fw, fh);
        else    LOGI("BFI Presenter: frame warp: the letterboxed cutscene ended (DLSS (Vulkan) output %ux%u)", w, h);
    }
}

static bool On() { return g_shared.frameWarp && g_shared.warpGame && g_shared.dlssHooks; }

static void FreeImg(DeviceData *d, Img &i)
{
    if (i.view) d->DestroyImageView(d->device, i.view, nullptr);
    if (i.img) d->DestroyImage(d->device, i.img, nullptr);
    if (i.mem) d->FreeMemory(d->device, i.mem, nullptr);
    i = Img();
}
static bool MakeImg(DeviceData *d, Img &i, VkFormat fmt, uint32_t w, uint32_t h,
                    VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT)
{
    VkImageCreateInfo ici = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = fmt;
    ici.extent = { w, h, 1 };
    ici.mipLevels = 1; ici.arrayLayers = 1; ici.samples = VK_SAMPLE_COUNT_1_BIT; ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = usage;
    ici.sharingMode = d->families.size() > 1 ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;
    ici.queueFamilyIndexCount = d->families.size() > 1 ? (uint32_t)d->families.size() : 0;
    ici.pQueueFamilyIndices = d->families.size() > 1 ? d->families.data() : nullptr;
    if (!CreateImageMem(d, ici, &i.img, &i.mem)) { i = Img(); return false; }
    VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vci.image = i.img;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = fmt;
    vci.subresourceRange = { (VkImageAspectFlags)(IsDepthFmt(fmt) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, 1 };
    if (d->CreateImageView(d->device, &vci, nullptr, &i.view) != VK_SUCCESS) { FreeImg(d, i); return false; }
    i.fmt = fmt; i.w = w; i.h = h;
    return true;
}
// The copy, on the game's command buffer before DLSS reads its inputs: the source to TRANSFER_SRC and back to the
// layout DLSS expects it in (DlssInputLayout, GENERAL by default), ours to SHADER_READ_ONLY for the motion pass.
static bool Copy(DeviceData *d, VkCommandBuffer cb, const ResVk &r, Img &dst)
{
    const bool depth = IsDepthFmt(r.format);
    if (!dst.img || dst.fmt != r.format || dst.w != r.w || dst.h != r.h)
    {
        if (dst.img) retired.push_back({ dst, Now() });
        dst = Img();
        if (!MakeImg(d, dst, r.format, r.w, r.h)) return false;
    }
    const VkImageLayout L = (VkImageLayout)g_shared.dlssLayout;
    VkImageSubresourceRange sr = r.range;
    sr.aspectMask = depth ? (VkImageAspectFlags)(VK_IMAGE_ASPECT_DEPTH_BIT | (HasStencil(r.format) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0)) : VK_IMAGE_ASPECT_COLOR_BIT;
    sr.levelCount = 1; sr.layerCount = 1;
    VkImageMemoryBarrier b[2] = {};
    b[0] = ImgBarrier(r.image, L, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    b[0].subresourceRange = sr;
    b[1] = ImgBarrier(dst.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
    if (depth) b[1].subresourceRange.aspectMask = sr.aspectMask;
    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
    VkImageCopy ic = {};
    const VkImageAspectFlags a = depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    ic.srcSubresource = { a, r.range.baseMipLevel, r.range.baseArrayLayer, 1 };
    ic.dstSubresource = { a, 0, 0, 1 };
    ic.extent = { r.w, r.h, 1 };
    d->CmdCopyImage(cb, r.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &ic);
    b[0] = ImgBarrier(r.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, L, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
    b[0].subresourceRange = sr;
    b[1] = ImgBarrier(dst.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_ACCESS_SHADER_READ_BIT);
    if (depth) b[1].subresourceRange.aspectMask = sr.aspectMask;
    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
    return true;
}

static void OnCreate(int feature, const void *params, void *h)
{
    if (!h || !Plaus(h) || !params || !Plaus(params)) return;
    Feat f = { feature, -1, 0, 0, 0, 0 };
    unsigned fl = 0;
    if (GetU(params, "DLSS.Feature.Create.Flags", fl)) f.flags = (int)fl;
    GetU(params, "Width", f.w); GetU(params, "Height", f.h); GetU(params, "OutWidth", f.ow); GetU(params, "OutHeight", f.oh);
    std::lock_guard<std::mutex> l(lk);
    feats[(uintptr_t)h] = f;
    static int logged = 0;
    if (logged++ < 8)
        LOGI("BFI Presenter: DLSS (Vulkan) feature %d created: render size %ux%u, flags 0x%x%s", feature, f.w, f.h, fl, f.flags < 0 ? " (not stated)" : "");
}

static void OnEval(VkCommandBuffer cmd, const void *h, const void *params)
{
    if (!On() || !cmd || !params || !Plaus(params)) return;
    DeviceData *d = GetDev(Key(cmd));
    if (!d || !d->CmdCopyImage) return;
    std::lock_guard<std::mutex> l(lk);
    nEval++;
    Feat f = { 0, -1, 0, 0, 0, 0 };
    auto it = h ? feats.find((uintptr_t)h) : feats.end();
    const bool known = it != feats.end();
    if (known) f = it->second;
    if (known && f.feature != kSR && f.feature != kRR) { nOther++; return; }
    if (!Layout(params)) return;
    const ResVk *mv = GetRes(params, "MotionVectors", "#\x27");
    if (!mv) { nNoMv++; return; }                                  // not an upscaler call (frame generation has names of its own)
    const ResVk *dp = GetRes(params, "Depth", "#\x3d");
    static int deepN = 0;
    const bool deep = (deepN++ % 120) == 0;                        // the pointers checked with a system call now and then
    if (!ResOk(mv, deep)) { nBad++; return; }
    if (dp && (!ResOk(dp, deep) || (!IsDepthFmt(dp->format) && dp->format != VK_FORMAT_R32_SFLOAT && dp->format != VK_FORMAT_R16_SFLOAT &&
                                    dp->format != VK_FORMAT_R16_UNORM))) dp = nullptr;
    float sx = 1.0f, sy = 1.0f;
    if (Get(params, slotF, "MV.Scale.X", &sx) != kSuccess) Get(params, slotF, "#\x2c", &sx);
    if (Get(params, slotF, "MV.Scale.Y", &sy) != kSuccess) Get(params, slotF, "#\x2d", &sy);
    unsigned reset = 0, rw = 0, rh = 0, flags = 0, mvX = 0, mvY = 0, dX = 0, dY = 0;
    GetU(params, "Reset", reset);
    GetU(params, "DLSS.Render.Subrect.Dimensions.Width", rw); GetU(params, "DLSS.Render.Subrect.Dimensions.Height", rh);
    GetU(params, "DLSS.Input.MV.Subrect.Base.X", mvX); GetU(params, "DLSS.Input.MV.Subrect.Base.Y", mvY);
    GetU(params, "DLSS.Input.Depth.Subrect.Base.X", dX); GetU(params, "DLSS.Input.Depth.Subrect.Base.Y", dY);
    if (!rw || !rh) { rw = f.w; rh = f.h; }
    bool flagsGiven = f.flags >= 0;
    if (flagsGiven) flags = (unsigned)f.flags;
    else if (GetU(params, "DLSS.Feature.Create.Flags", flags)) flagsGiven = true;
    else flags = kMVLowRes | kDepthInverted;                       // not stated: as most current engines
    const bool low = (flags & kMVLowRes) != 0;
    if (!rw || !rh) { rw = mv->w; rh = mv->h; }
    {
        // the output size: from the feature's creation, else from the call's parameters (usually the same block)
        unsigned ow = f.ow, oh = f.oh;
        if (!ow || !oh) { GetU(params, "OutWidth", ow); GetU(params, "OutHeight", oh); }
        const uint32_t fw = screenW.load(), fh = screenH.load();
        if (ow && oh && fw && fh && (uint64_t)mv->w * mv->h >= mainArea) NoteLetterbox(oh < 0.9 * fh && ow >= 0.9 * fw, ow, oh, fw, fh);
    }
    if (ringDev && ringDev != d) return;                           // one device
    {
        const double tn = Now();
        const uint64_t area = (uint64_t)mv->w * mv->h;
        if (area < mainArea && tn - mainSeen < 0.5) { nSide++; return; }   // a smaller view while the main one is current
        if (area != mainArea && mainArea)
        {
            static int sideLogged = 0;
            if (area > mainArea && sideLogged++ < 2)
                LOGI("BFI Presenter: frame warp, the game's own motion: DLSS (Vulkan) upscales more than one view (%ux%u and %ux%u) -- only "
                     "the largest is used", mainW, mainH, mv->w, mv->h);
        }
        mainArea = area; mainSeen = tn; mainW = mv->w; mainH = mv->h;
    }
    // copies retired after a size change wait for the GPU; if they pile up (sizes changing all the time) the call is skipped
    if (retired.size() > 12) { nBad++; return; }
    ringDev = d;
    const int k = (int)(seq % kRing);
    Entry &e = ring[k];
    if (!Copy(d, cmd, *mv, e.mv)) { nBad++; return; }
    e.hasDepth = dp && Copy(d, cmd, *dp, e.dp);
    e.mvScale[0] = sx / (float)(low ? rw : mv->w);
    e.mvScale[1] = sy / (float)(low ? rh : mv->h);
    if (low) { e.mvMap[0] = (float)rw; e.mvMap[1] = (float)rh; e.mvMap[2] = (float)mvX; e.mvMap[3] = (float)mvY; }
    else { e.mvMap[0] = (float)mv->w; e.mvMap[1] = (float)mv->h; e.mvMap[2] = e.mvMap[3] = 0.0f; }
    if (e.hasDepth)
    {
        // depth at the render size (its subrect), or the whole texture when it is the output size
        if (dp->w > rw + rw / 8) { e.dMap[0] = (float)dp->w; e.dMap[1] = (float)dp->h; e.dMap[2] = e.dMap[3] = 0.0f; }
        else { e.dMap[0] = (float)rw; e.dMap[1] = (float)rh; e.dMap[2] = (float)dX; e.dMap[3] = (float)dY; }
    }
    e.depthRev = (flags & kDepthInverted) != 0;
    e.reset = reset != 0;
    if (pendN >= 2) { pend[0] = pend[1]; pendN = 1; }             // a present that never came: the older copy is dropped
    pend[pendN++] = k;
    latest = k;
    seq++;
    nUsed++;
    const int st = e.hasDepth ? 1 : 2;
    if (state.exchange(st) != st)
        LOGI("BFI Presenter: frame warp, the game's own motion: the game's motion vectors (%ux%u)%s from DLSS (Vulkan) are used", mv->w, mv->h,
             e.hasDepth ? " and depth" : ", without depth");
    // 1.0.60 t5: whenever the render size, the vectors' place or scale, or the output size change (a game rendering at a
    // varying resolution reads its vectors from a part of the texture)
    {
        static unsigned last[10] = {}; static int changes = 0;
        unsigned ow = f.ow, oh = f.oh;
        if (!ow || !oh) { GetU(params, "OutWidth", ow); GetU(params, "OutHeight", oh); }
        const unsigned cur[10] = { rw, rh, mvX, mvY, ow, oh, mv->w, mv->h, (unsigned)(sx * 1000.0f), (unsigned)(sy * 1000.0f) };
        if (memcmp(cur, last, sizeof(cur)) != 0)
        {
            memcpy(last, cur, sizeof(cur));
            if (changes++ < 40)
                LOGI("BFI Presenter: DLSS (Vulkan) call: render %ux%u at %u,%u in vectors %ux%u, output %ux%u, scale %.3g x %.3g, screen %ux%u",
                     rw, rh, mvX, mvY, mv->w, mv->h, ow, oh, sx, sy, screenW.load(), screenH.load());
        }
    }
    static int logged = 0;
    if (logged < 4)
    {
        logged++;
        LOGI("BFI Presenter: DLSS (Vulkan) call (feature %d%s): vectors %ux%u format %d%s, scale %.3g x %.3g, render %ux%u, depth %s (format %d), "
             "flags 0x%x%s", known ? f.feature : -1, known ? "" : ", created before the hook", mv->w, mv->h, (int)mv->format,
             low ? " (render size)" : " (output size)", sx, sy, rw, rh, e.hasDepth ? ((flags & kDepthInverted) ? "reversed" : "standard") : "none",
             dp ? (int)dp->format : -1, flags, flagsGiven ? "" : " (assumed: not stated)");
    }
}

static bool EnsureGpu(DeviceData *d)
{
    if (pso) return true;
    if (gpuFailed || !d->CreateComputePipelines || !d->CmdDispatch) return false;
    VkDevice dv = d->device;
    VkSamplerCreateInfo smi = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    smi.magFilter = smi.minFilter = VK_FILTER_NEAREST;
    smi.addressModeU = smi.addressModeV = smi.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    bool ok = d->CreateSampler(dv, &smi, nullptr, &nearest) == VK_SUCCESS;
    VkDescriptorSetLayoutBinding b[6] = {};
    for (int i = 0; i < 6; i++)
    {
        b[i].binding = (uint32_t)i;
        b[i].descriptorType = i != 2 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo dli = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    dli.bindingCount = 6; dli.pBindings = b;   // 4, 5 (1.0.60): the HUD capture's copies after and before the HUD
    ok = ok && d->CreateDescriptorSetLayout(dv, &dli, nullptr, &dsl) == VK_SUCCESS;
    VkPushConstantRange pr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(GPush) };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1; pli.pSetLayouts = &dsl; pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pr;
    ok = ok && d->CreatePipelineLayout(dv, &pli, nullptr, &pl) == VK_SUCCESS;
    if (ok) { cs = MakeShader(d, kGameFlowSpv, sizeof(kGameFlowSpv)); ok = cs != VK_NULL_HANDLE; }
    VkPipeline p = ok ? MakeComputePipeline(d, pl, cs) : VK_NULL_HANDLE;
    ok = p != VK_NULL_HANDLE;
    if (ok)
    {
        VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 5 * kRing * kStage }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kRing * kStage } };
        VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        dpi.maxSets = kRing * kStage; dpi.poolSizeCount = 2; dpi.pPoolSizes = ps;
        ok = d->CreateDescriptorPool(dv, &dpi, nullptr, &pool) == VK_SUCCESS;
        VkDescriptorSetLayout l[kRing * kStage];
        for (uint32_t i = 0; i < kRing * kStage; i++) l[i] = dsl;
        VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        dai.descriptorPool = pool; dai.descriptorSetCount = kRing * kStage; dai.pSetLayouts = l;
        ok = ok && d->AllocateDescriptorSets(dv, &dai, &sets[0][0]) == VK_SUCCESS;
    }
    if (!ok)
    {
        gpuFailed = true;
        if (p) d->DestroyPipeline(dv, p, nullptr);
        LOGW("BFI Presenter: frame warp, the game's own motion: its motion pass could not be made (Vulkan) -- the measured motion is used");
        return false;
    }
    pso = p;
    return true;
}

// 1.0.76 test, FrameWarpSelfTune (as DX's gmo self-tune): every third game frame its motion is made three more times, with
// Edge dilation one texel less than the centre, the centre and one more, and the frame is kept; at the next game frame those
// three move it on and are compared with the frame as rendered, near depth edges that move (shaders/tunescore.comp). The
// scores (a quarter of the frame's size) are read back after that slot's copy fence and summed over 3 s windows. With 2
// (adjust), the centre follows the scores half a texel at a time and is kept per game; what is used is the centre less
// the lean. Nothing shown changes in measure-only mode.
struct TuneBuf { VkBuffer b = VK_NULL_HANDLE; VkDeviceMemory m = VK_NULL_HANDLE; float *p = nullptr; };
static Img tuneCand[2][3], tuneFrame[2], tuneScore;
static TuneBuf tuneRb[kStage];
static bool tuneInit = false, tuneFailed = false;       // tuneInit: the images above are in GENERAL
static uint32_t tuneSW = 0, tuneSH = 0;
static VkDescriptorSetLayout tdsl = VK_NULL_HANDLE; static VkPipelineLayout tpl = VK_NULL_HANDLE; static VkShaderModule tcs = VK_NULL_HANDLE;
static VkPipeline tpso = VK_NULL_HANDLE; static VkSampler tlin = VK_NULL_HANDLE; static VkDescriptorPool tpool = VK_NULL_HANDLE;
static VkDescriptorSet tCandSet[kStage][3] = {}, tScoreSet[kStage] = {};
static float tuneD[2][3] = {}, tuneRbD[kStage][3] = {};
// t24, the vector scale check: what each candidate set is (0 the self-tune's Edge dilation, 1 scales 0.5/0.667/1, 2 scales
// 1/1.5/2), taken in turn with the self-tune's; per 5 s window each set's errors summed, read as against 1.0 in the same frames
static int tuneKind[2] = {}, tuneRbKind[kStage] = {}; static unsigned tuneKindSeq = 0;
// t25: scored on the frames from before ReShade's effects where the slot has one (FrameWarpStillBeforeEffects): a CRT mask,
// scanlines or grain stay put on screen while the picture moves, so after them every moved candidate is worse than none
static bool tunePre[2] = {};
static const float kScaleSet[2][3] = { { 0.5f, 2.0f / 3.0f, 1.0f }, { 1.0f, 1.5f, 2.0f } };
static double scAcc[2][3] = {}, scBase[2] = {}, scT = 0.0; static uint64_t scN[2] = {}; static int scFrames[2] = {};
static char scText[220] = "";
static uint64_t tuneSeq = 0, tuneMade[2] = {};
static int tuneCur = 0;
static bool tuneRbPend[kStage] = {};
static double tuneAcc[3] = {}, tuneAccBase = 0.0, tuneAccT = 0.0; static uint64_t tuneAccN = 0; static int tuneAccFrames = 0;
static float tuneAccD[3] = { -1.0f, -1.0f, -1.0f };
static std::mutex tuneLk; static char tuneText[200] = "";
static float tuneC = -1.0f; static int tuneWant = 0, tuneStreak = 0, tuneModeSeen = 0, tuneReadSeen = -1;
struct RetiredBuf { TuneBuf b; double t; };
static std::vector<RetiredBuf> retiredBufs;

// 1.0.77: once settled (8 windows with real motion and no step; 4 when it checks again) the scoring rests -- 2 minutes, then 4, 8
// and 10 at most -- instead of costing GPU time for scores that keep changing sides within half a percent (Hellraiser, DriveClub-PC)
static int tuneQuiet = 0; static double tuneRestUntil = 0.0, tuneRestLen = 0.0;
static bool TuneResting() { return g_shared.warpTune == 2 && tuneRestUntil > Now(); }
static float TuneCenter()
{
    if (g_shared.warpTune != 2) { tuneModeSeen = g_shared.warpTune; return g_shared.warpDilate; }
    const int rd = g_tuneDilRead.load();
    if (tuneC < 0.0f || tuneModeSeen != 2 || rd != tuneReadSeen)
    {
        tuneC = rd >= 1 ? (float)(rd - 1) * 0.5f : std::min(kDilMax, g_shared.warpDilate + g_shared.warpTuneLean);   // so it starts where it is set
        tuneModeSeen = 2; tuneReadSeen = rd; tuneWant = tuneStreak = 0; tuneQuiet = 0; tuneRestUntil = tuneRestLen = 0.0;
        LOGI("BFI Presenter: frame warp self-tune: adjusting Edge dilation -- scores centred on %.1f (%s), used %.1f (lean %.1f)",
             tuneC, rd >= 1 ? "kept for this game" : "as set", std::max(0.0f, tuneC - g_shared.warpTuneLean), g_shared.warpTuneLean);
    }
    return tuneC;
}
// The reach the frame's motion is made with: as set, or with FrameWarpSelfTune = 2 the tuned one less the lean.
static float DilateUsed() { return g_shared.warpTune == 2 ? std::max(0.0f, TuneCenter() - g_shared.warpTuneLean) : g_shared.warpDilate; }

static void FreeBuf(DeviceData *d, TuneBuf &b)
{
    if (b.p) d->UnmapMemory(d->device, b.m);
    if (b.b) d->DestroyBuffer(d->device, b.b, nullptr);
    if (b.m) d->FreeMemory(d->device, b.m, nullptr);
    b = TuneBuf();
}
// The images and readbacks (anew when the frame's size or format changes; the old ones are freed a second later, as the
// ring's), the score pass and its sets (once).
static bool TuneEnsure(DeviceData *d, Swapchain *sc)
{
    if (tuneFailed) return false;
    VkDevice dv = d->device;
    if (!tpso)
    {
        VkSamplerCreateInfo smi = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
        smi.magFilter = smi.minFilter = VK_FILTER_LINEAR;
        smi.addressModeU = smi.addressModeV = smi.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        bool ok = d->CreateSampler(dv, &smi, nullptr, &tlin) == VK_SUCCESS;
        VkDescriptorSetLayoutBinding b[6] = {};
        for (int i = 0; i < 6; i++)
        {
            b[i].binding = (uint32_t)i;
            b[i].descriptorType = i != 5 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            b[i].descriptorCount = 1;
            b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo dli = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        dli.bindingCount = 6; dli.pBindings = b;
        ok = ok && d->CreateDescriptorSetLayout(dv, &dli, nullptr, &tdsl) == VK_SUCCESS;
        VkPushConstantRange tpr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 16 };
        VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        pli.setLayoutCount = 1; pli.pSetLayouts = &tdsl; pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &tpr;
        ok = ok && d->CreatePipelineLayout(dv, &pli, nullptr, &tpl) == VK_SUCCESS;
        if (ok) { tcs = MakeShader(d, kTuneScoreSpv, sizeof(kTuneScoreSpv)); ok = tcs != VK_NULL_HANDLE; }
        VkPipeline p = ok ? MakeComputePipeline(d, tpl, tcs) : VK_NULL_HANDLE;
        ok = p != VK_NULL_HANDLE;
        if (ok)
        {
            // per slot: three sets of the motion pass's layout (a candidate each) and the score pass's
            VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, (5 * 3 + 5) * kStage }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4 * kStage } };
            VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
            dpi.maxSets = 4 * kStage; dpi.poolSizeCount = 2; dpi.pPoolSizes = ps;
            ok = d->CreateDescriptorPool(dv, &dpi, nullptr, &tpool) == VK_SUCCESS;
            VkDescriptorSetLayout l[3 * kStage];
            for (uint32_t i = 0; i < 3 * kStage; i++) l[i] = dsl;
            VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
            dai.descriptorPool = tpool; dai.descriptorSetCount = 3 * kStage; dai.pSetLayouts = l;
            ok = ok && d->AllocateDescriptorSets(dv, &dai, &tCandSet[0][0]) == VK_SUCCESS;
            for (uint32_t i = 0; i < kStage; i++) l[i] = tdsl;
            dai.descriptorSetCount = kStage;
            ok = ok && d->AllocateDescriptorSets(dv, &dai, &tScoreSet[0]) == VK_SUCCESS;
        }
        if (!ok)
        {
            tuneFailed = true;
            if (p) d->DestroyPipeline(dv, p, nullptr);
            LOGW("BFI Presenter: frame warp self-tune: its pass could not be made (Vulkan)");
            return false;
        }
        tpso = p;
    }
    const uint32_t sw = std::max(16u, sc->extent.width / 4), sh = std::max(16u, sc->extent.height / 4);
    if (tuneCand[0][0].img && tuneCand[0][0].w == sc->gW && tuneCand[0][0].h == sc->gH && tuneFrame[0].w == sc->extent.width &&
        tuneFrame[0].h == sc->extent.height && tuneFrame[0].fmt == sc->format && tuneSW == sw && tuneSH == sh) return true;
    const double tn = Now();
    for (int i = 0; i < 2; i++)
    {
        for (int k = 0; k < 3; k++) if (tuneCand[i][k].img) { retired.push_back({ tuneCand[i][k], tn }); tuneCand[i][k] = Img(); }
        if (tuneFrame[i].img) { retired.push_back({ tuneFrame[i], tn }); tuneFrame[i] = Img(); }
    }
    if (tuneScore.img) { retired.push_back({ tuneScore, tn }); tuneScore = Img(); }
    for (uint32_t i = 0; i < kStage; i++) { if (tuneRb[i].b) retiredBufs.push_back({ tuneRb[i], tn }); tuneRb[i] = TuneBuf(); tuneRbPend[i] = false; }
    tuneMade[0] = tuneMade[1] = 0; tuneInit = false;
    bool ok = true;
    for (int i = 0; ok && i < 2; i++)
    {
        for (int k = 0; ok && k < 3; k++)
            ok = MakeImg(d, tuneCand[i][k], VK_FORMAT_R16G16B16A16_SFLOAT, sc->gW, sc->gH, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        ok = ok && MakeImg(d, tuneFrame[i], sc->format, sc->extent.width, sc->extent.height, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    }
    ok = ok && MakeImg(d, tuneScore, VK_FORMAT_R32G32B32A32_SFLOAT, sw, sh, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    for (uint32_t i = 0; ok && i < kStage; i++)
    {
        VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        bci.size = (VkDeviceSize)sw * sh * 16;
        bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        ok = d->CreateBuffer(dv, &bci, nullptr, &tuneRb[i].b) == VK_SUCCESS;
        if (!ok) break;
        VkMemoryRequirements mr;
        d->GetBufferMemoryRequirements(dv, tuneRb[i].b, &mr);
        VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        ai.allocationSize = mr.size;
        // t23: cached system memory -- the CPU reads all of it every third game frame; t22 took the first host-visible
        // type, which with Resizable BAR is video memory read across PCIe (DriveClub fell from 60 to about 33 fps)
        ai.memoryTypeIndex = FindMemType(d, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                                                               VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
        if (ai.memoryTypeIndex == UINT32_MAX)
            ai.memoryTypeIndex = FindMemType(d, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (i == 0 && ai.memoryTypeIndex != UINT32_MAX)
            LOGI("BFI Presenter: frame warp self-tune: scores read back from memory type %u (flags 0x%X)", ai.memoryTypeIndex,
                 (unsigned)d->mem.memoryTypes[ai.memoryTypeIndex].propertyFlags);
        ok = ai.memoryTypeIndex != UINT32_MAX && d->AllocateMemory(dv, &ai, nullptr, &tuneRb[i].m) == VK_SUCCESS &&
             d->BindBufferMemory(dv, tuneRb[i].b, tuneRb[i].m, 0) == VK_SUCCESS &&
             d->MapMemory(dv, tuneRb[i].m, 0, VK_WHOLE_SIZE, 0, (void **)&tuneRb[i].p) == VK_SUCCESS && tuneRb[i].p;
    }
    if (!ok)
    {
        for (int i = 0; i < 2; i++) { for (int k = 0; k < 3; k++) FreeImg(d, tuneCand[i][k]); FreeImg(d, tuneFrame[i]); }
        FreeImg(d, tuneScore);
        for (uint32_t i = 0; i < kStage; i++) FreeBuf(d, tuneRb[i]);
        tuneFailed = true;
        LOGW("BFI Presenter: frame warp self-tune: its images could not be made (Vulkan)");
        return false;
    }
    tuneSW = sw; tuneSH = sh;
    LOGI("BFI Presenter: frame warp self-tune: on -- scores at %ux%u, motion %ux%u (Vulkan)", sw, sh, sc->gW, sc->gH);
    return true;
}
// t24, the vector scale check: one set's sums; every 5 s, each scale's error against 1.0's in the same frames, logged.
static void ScaleHarvest(int set, const double *e, double base, uint64_t n)
{
    if (scT == 0.0) scT = Now();
    if (n >= 500)
    {
        for (int k = 0; k < 3; k++) scAcc[set][k] += e[k];
        scBase[set] += base; scN[set] += n; scFrames[set]++;
    }
    if (Now() - scT < 5.0) return;
    if (scN[0] && scN[1])
    {
        const double one0 = scAcc[0][2], one1 = scAcc[1][0];
        const float r[5] = { 0.5f, 2.0f / 3.0f, 1.0f, 1.5f, 2.0f };
        double rel[5] = { one0 > 0 ? scAcc[0][0] / one0 : 1.0, one0 > 0 ? scAcc[0][1] / one0 : 1.0, 1.0,
                          one1 > 0 ? scAcc[1][1] / one1 : 1.0, one1 > 0 ? scAcc[1][2] / one1 : 1.0 };
        int b = 0;
        for (int i = 1; i < 5; i++) if (rel[i] < rel[b]) b = i;
        const double err1 = (scAcc[0][2] + scAcc[1][0]) / (double)(scN[0] + scN[1]);
        const double unm = (scBase[0] + scBase[1]) / (double)(scN[0] + scN[1]);
        const bool moving = unm > err1 * rel[b] * 1.25;
        char t[220];
        snprintf(t, sizeof(t), "0.5: %+.1f%%, 0.667: %+.1f%%, 1.0: %.4f, 1.5: %+.1f%%, 2.0: %+.1f%% -- best %.3f%s (%d+%d frames, unmoved %.4f; set now %.3f)",
                 100.0 * (rel[0] - 1.0), 100.0 * (rel[1] - 1.0), err1, 100.0 * (rel[3] - 1.0), 100.0 * (rel[4] - 1.0), r[b],
                 moving ? "" : " (too little motion to tell)", scFrames[0], scFrames[1], unm, g_shared.warpGameScale);
        { std::lock_guard<std::mutex> l(tuneLk); snprintf(scText, sizeof(scText), "%s", t); }
        static int logs = 0;
        if (logs++ < 400) LOGI("BFI Presenter: motion vector scale check (measure only), error of the game's motion by scale: %s", t);
    }
    for (int i = 0; i < 2; i++) { for (int k = 0; k < 3; k++) scAcc[i][k] = 0.0; scBase[i] = 0.0; scN[i] = 0; scFrames[i] = 0; }
    scT = Now();
}
static void ScaleTextNow(char *w, size_t n) { std::lock_guard<std::mutex> l(tuneLk); snprintf(w, n, "%s", scText); }
// Slot s's readback, from when it was last used (its copy fence was waited for): summed, and every 3 s logged.
static void TuneHarvest(uint32_t s)
{
    if (!tuneRbPend[s] || !tuneRb[s].p) return;
    tuneRbPend[s] = false;
    double e[3] = {}, base = 0.0; uint64_t n = 0;
    const double h0 = Now();
    const float *v = tuneRb[s].p;
    for (uint64_t i = 0, N = (uint64_t)tuneSW * tuneSH; i < N; i++, v += 4)
    {
        if (!(v[3] >= 1.0f && v[3] < 2.0f)) continue;
        e[0] += v[0]; e[1] += v[1]; e[2] += v[2]; base += (v[3] - 1.0f) / 0.999f; n++;
    }
    if (tuneRbKind[s] != 0) { ScaleHarvest(tuneRbKind[s] - 1, e, base, n); return; }
    {   // the reading is on the game's present: its cost, the most in each 10 s
        static double worst = 0.0, winT = 0.0; static int logs = 0;
        worst = std::max(worst, (Now() - h0) * 1000.0);
        if (Now() - winT > 10.0) { if (winT > 0.0 && logs++ < 30) LOGI("BFI Presenter: frame warp self-tune: reading the scores took up to %.2f ms (last 10 s)", worst); worst = 0.0; winT = Now(); }
    }
    if (g_shared.warpTune == 2 && tuneRestUntil > 0.0)
    {
        if (TuneResting()) return;                         // made before the rest began
        tuneRestUntil = 0.0;                               // checking again: the windows start anew
        for (int k = 0; k < 3; k++) tuneAcc[k] = 0.0;
        tuneAccBase = 0.0; tuneAccN = 0; tuneAccFrames = 0; tuneAccT = Now();
    }
    if (tuneRbD[s][0] != tuneAccD[0] || tuneRbD[s][1] != tuneAccD[1] || tuneRbD[s][2] != tuneAccD[2])
    {   // the setting changed: start again
        for (int k = 0; k < 3; k++) { tuneAcc[k] = 0.0; tuneAccD[k] = tuneRbD[s][k]; }
        tuneAccBase = 0.0; tuneAccN = 0; tuneAccFrames = 0; tuneAccT = Now();
    }
    if (n < 200) return;                                   // hardly any moving edges: not counted
    for (int k = 0; k < 3; k++) tuneAcc[k] += e[k];
    tuneAccBase += base; tuneAccN += n; tuneAccFrames++;
    if (Now() - tuneAccT < 3.0 || tuneAccN == 0) return;
    const double m[3] = { tuneAcc[0] / tuneAccN, tuneAcc[1] / tuneAccN, tuneAcc[2] / tuneAccN };
    const int b = m[0] <= m[1] && m[0] <= m[2] ? 0 : (m[1] <= m[2] ? 1 : 2);
    char t[200];
    snprintf(t, sizeof(t), "%.1f: %.2f%%, %.1f (%s): %.4f, %.1f: %.2f%% -- best %.1f (%d frames, unmoved %.4f)",
             tuneAccD[0], m[1] > 0.0 ? 100.0 * (m[0] - m[1]) / m[1] : 0.0, tuneAccD[1], g_shared.warpTune == 2 ? "centre" : "set", m[1],
             tuneAccD[2], m[1] > 0.0 ? 100.0 * (m[2] - m[1]) / m[1] : 0.0, tuneAccD[b], tuneAccFrames, tuneAccBase / tuneAccN);
    // As DX (t15/t16): half a texel towards a side 0.5% better than the centre and the other side, once three windows in a
    // row agree; only windows with real motion (the frame unmoved 25% worse than warp's) count, others reset the run.
    const bool tuneMoving = tuneAccBase / std::max<uint64_t>(tuneAccN, 1) > m[1] * 1.25;
    if (g_shared.warpTune == 2 && tuneC >= 0.0f && tuneAccD[1] == tuneC && !tuneMoving) { tuneWant = 0; tuneStreak = 0; }
    if (g_shared.warpTune == 2 && tuneC >= 0.0f && tuneAccD[1] == tuneC && tuneMoving)
    {
        int want = 0;
        if (m[0] < m[1] * 0.995 && m[0] <= m[2] && tuneAccD[0] < tuneC) want = -1;
        else if (m[2] < m[1] * 0.995 && m[2] < m[0] && tuneAccD[2] > tuneC) want = 1;
        tuneStreak = (want != 0 && want == tuneWant) ? tuneStreak + 1 : (want != 0 ? 1 : 0);
        tuneWant = want;
        if (tuneAccFrames >= 10) tuneQuiet++;
        if (tuneStreak >= 3)
        {
            const float was = tuneC;
            tuneC = std::max(0.0f, std::min(std::max(5.0f, tuneC), tuneC + 0.5f * (float)want));   // up to 5 (t4-t9: 10): in a real game 10 smears far too much (Oblivion)
            tuneStreak = 0; tuneWant = 0;
            if (tuneC != was)
            {
                tuneQuiet = 0; tuneRestLen = 0.0;
                g_learnTuneDil = (int)std::lround(tuneC * 2.0f) + 1; g_tuneDilRead = (int)std::lround(tuneC * 2.0f) + 1; tuneReadSeen = g_tuneDilRead.load();
                LOGI("BFI Presenter: frame warp self-tune: scores best %s -- centred on %.1f now, Edge dilation used %.1f (lean %.1f)",
                     want < 0 ? "lower" : "higher", tuneC, std::max(0.0f, tuneC - g_shared.warpTuneLean), g_shared.warpTuneLean);
            }
        }
    }
    if (g_shared.warpTune == 2 && tuneC >= 0.0f)
    {
        char t2[200];
        snprintf(t2, sizeof(t2), "%s | using %.1f", t, std::max(0.0f, tuneC - g_shared.warpTuneLean));
        snprintf(t, sizeof(t), "%s", t2);
    }
    { std::lock_guard<std::mutex> l(tuneLk); snprintf(tuneText, sizeof(tuneText), "%s", t); }
    static int logs = 0;
    if (logs++ < 400) LOGI("BFI Presenter: frame warp self-tune, error at moving depth edges by Edge dilation: %s", t);
    if (g_shared.warpTune == 2 && tuneStreak < 2 && tuneQuiet >= (tuneRestLen > 0.0 ? 4 : 8))
    {
        tuneQuiet = 0;
        tuneRestLen = tuneRestLen > 0.0 ? std::min(600.0, tuneRestLen * 2.0) : 120.0;
        tuneRestUntil = Now() + tuneRestLen;
        const float use = std::max(0.0f, tuneC - g_shared.warpTuneLean);
        LOGI("BFI Presenter: frame warp self-tune: settled -- centred on %.1f, Edge dilation used %.1f; the scoring rests for %.0f minutes", tuneC, use, tuneRestLen / 60.0);
        std::lock_guard<std::mutex> l(tuneLk);
        snprintf(tuneText, sizeof(tuneText), "Settled: using %.1f. Not measuring now (no GPU cost); checks again every %.0f minutes.", use, tuneRestLen / 60.0);
    }
    for (int k = 0; k < 3; k++) tuneAcc[k] = 0.0;
    tuneAccBase = 0.0; tuneAccN = 0; tuneAccFrames = 0; tuneAccT = Now();
}
static void TuneTextNow(char *w, size_t n) { std::lock_guard<std::mutex> l(tuneLk); snprintf(w, n, "%s", tuneText); }
// After the motion pass on this slot's command buffer: the candidates and the kept frame (every third game frame), and the
// scores of the last ones against this frame (the next game frame).
static void TuneRecord(DeviceData *d, Swapchain *sc, uint32_t slot, VkCommandBuffer cb, const GPush &gp, bool cut, const VkDescriptorImageInfo *in6)
{
    if (!TuneEnsure(d, sc)) return;
    const int cur = tuneCur, prev = 1 - tuneCur;
    const bool make = tuneSeq % 3 == 0 && !cut;
    const bool pre = sc->preOk[slot] && sc->pre[slot] && sc->preView[slot];
    const bool score = !cut && tuneMade[prev] != 0 && tuneMade[prev] + 1 == tuneSeq && tunePre[prev] == pre;
    if (!make && !score) return;
    // everything earlier on this queue that wrote or read these (an earlier slot's tune passes), and this command buffer's
    // copy into the staging slot, done first
    std::vector<VkImageMemoryBarrier> ib;
    if (!tuneInit)
    {
        for (int i = 0; i < 2; i++)
        {
            for (int k = 0; k < 3; k++) ib.push_back(ImgBarrier(tuneCand[i][k].img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, 0));
            ib.push_back(ImgBarrier(tuneFrame[i].img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, 0));
        }
        ib.push_back(ImgBarrier(tuneScore.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, 0));
        tuneInit = true;
    }
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                          1, &mb, 0, nullptr, (uint32_t)ib.size(), ib.empty() ? nullptr : ib.data());
    if (score)
    {
        VkDescriptorImageInfo ii[6] = { { tlin, tuneFrame[prev].view, VK_IMAGE_LAYOUT_GENERAL },
                                        { tlin, pre ? sc->preView[slot] : sc->stageView[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                        { nearest, tuneCand[prev][0].view, VK_IMAGE_LAYOUT_GENERAL },
                                        { nearest, tuneCand[prev][1].view, VK_IMAGE_LAYOUT_GENERAL },
                                        { nearest, tuneCand[prev][2].view, VK_IMAGE_LAYOUT_GENERAL },
                                        { VK_NULL_HANDLE, tuneScore.view, VK_IMAGE_LAYOUT_GENERAL } };
        VkWriteDescriptorSet wr[6] = {};
        for (int i = 0; i < 6; i++)
        {
            wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            wr[i].dstSet = tScoreSet[slot]; wr[i].dstBinding = (uint32_t)i; wr[i].descriptorCount = 1;
            wr[i].descriptorType = i != 5 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            wr[i].pImageInfo = &ii[i];
        }
        d->UpdateDescriptorSets(d->device, 6, wr, 0, nullptr);
        d->CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, tpso);
        d->CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, tpl, 0, 1, &tScoreSet[slot], 0, nullptr);
        const uint32_t pm[4] = { tuneKind[prev] != 0 ? 1u : 0u, 0u, 0u, 0u };
        d->CmdPushConstants(cb, tpl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pm), pm);
        d->CmdDispatch(cb, (tuneSW + 7) / 8, (tuneSH + 7) / 8, 1);
        mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
        VkBufferImageCopy bic = {};
        bic.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        bic.imageExtent = { tuneSW, tuneSH, 1 };
        d->CmdCopyImageToBuffer(cb, tuneScore.img, VK_IMAGE_LAYOUT_GENERAL, tuneRb[slot].b, 1, &bic);
        mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
        tuneRbPend[slot] = true;
        for (int k = 0; k < 3; k++) tuneRbD[slot][k] = tuneD[prev][k];
        tuneRbKind[slot] = tuneKind[prev];
    }
    if (make)
    {
        // which set: the self-tune's and the scale check's two in turn, as switched on
        int kinds[3], nk = 0;
        if (g_shared.warpTune && !TuneResting()) kinds[nk++] = 0;
        if (g_shared.warpScaleChk) { kinds[nk++] = 1; kinds[nk++] = 2; }
        const int kind = nk ? kinds[tuneKindSeq++ % (unsigned)nk] : 0;
        tuneKind[cur] = kind;
        const float c = kind == 0 ? TuneCenter() : DilateUsed();
        const float cd[3] = { std::max(0.0f, c - 1.0f), c, std::min(kDilMax + 1.0f, c + 1.0f) };
        d->CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pso);
        for (int k = 0; k < 3; k++)
        {
            VkDescriptorImageInfo ii[6];
            for (int i = 0; i < 6; i++) ii[i] = in6[i];
            ii[2].imageView = tuneCand[cur][k].view;
            VkWriteDescriptorSet wr[6] = {};
            for (int i = 0; i < 6; i++)
            {
                wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                wr[i].dstSet = tCandSet[slot][k]; wr[i].dstBinding = (uint32_t)i; wr[i].descriptorCount = 1;
                wr[i].descriptorType = i != 2 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
                wr[i].pImageInfo = &ii[i];
            }
            d->UpdateDescriptorSets(d->device, 6, wr, 0, nullptr);
            GPush gk = gp;
            if (kind == 0) gk.flags = (gp.flags & ~((15u << 4) | 4096u)) | DilBits(cd[k]);
            else
            {   // the vectors as handed over times this scale (instead of the scale set); the reach as used
                const float r = kScaleSet[kind - 1][k] / std::max(0.01f, g_shared.warpGameScale);
                gk.mvScale[0] = gp.mvScale[0] * r; gk.mvScale[1] = gp.mvScale[1] * r;
            }
            d->CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &tCandSet[slot][k], 0, nullptr);
            d->CmdPushConstants(cb, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(gk), &gk);
            d->CmdDispatch(cb, (sc->gW + 7) / 8, (sc->gH + 7) / 8, 1);
            tuneD[cur][k] = kind == 0 ? cd[k] : -1.0f - (float)kind;   // the scale sets never match the self-tune's
        }
        VkImageCopy ic = {};
        ic.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        ic.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        ic.extent = { sc->extent.width, sc->extent.height, 1 };
        const VkImage src = pre ? sc->pre[slot] : sc->stage[slot];
        VkImageMemoryBarrier sb = ImgBarrier(src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                             VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &sb);
        d->CmdCopyImage(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, tuneFrame[cur].img, VK_IMAGE_LAYOUT_GENERAL, 1, &ic);
        sb = ImgBarrier(src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT, 0);
        d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &sb);
        tuneMade[cur] = tuneSeq;
        tunePre[cur] = pre;
        static int preLogged = -1;
        if (preLogged != (int)pre)
        {
            preLogged = (int)pre;
            LOGI("BFI Presenter: frame warp self-tune / scale check: scored on the frames %s", pre ? "from before ReShade's effects" : "as presented (with ReShade's effects)");
        }
        tuneCur = prev;
    }
}

// At the game's present, on the command buffer that copies its frame into staging slot `slot` (before it is ended):
// the motion texture for that frame, from the vectors of the DLSS call that belongs to it.
static void AtPresent(DeviceData *d, Swapchain *sc, uint32_t slot, VkCommandBuffer cb)
{
    if (slot >= kStage) return;
    sc->gPend[slot] = false;
    std::lock_guard<std::mutex> l(lk);
    const double tn = Now();
    for (size_t i = 0; i < retired.size();)
    {
        if (tn - retired[i].t > 1.0) { FreeImg(ringDev ? ringDev : d, retired[i].i); retired[i] = retired.back(); retired.pop_back(); }
        else i++;
    }
    for (size_t i = 0; i < retiredBufs.size();)
    {
        if (tn - retiredBufs[i].t > 1.0) { FreeBuf(ringDev ? ringDev : d, retiredBufs[i].b); retiredBufs[i] = retiredBufs.back(); retiredBufs.pop_back(); }
        else i++;
    }
    TuneHarvest(slot);                                         // 1.0.76 test: the self-tune's scores from this slot's last use
    screenW = sc->extent.width; screenH = sc->extent.height;
    if (!On() || d != ringDev || !sc->gFlow[slot]) { pendN = 0; latest = -1; return; }
    const int f = std::max(1, g_vkFgFactor.load());
    int k;
    float scale = 1.0f, lag = 0.0f;
    if (f > 1)
    {
        // frame generation: every present uses the latest vectors, at its share of a rendered frame's motion; the i-th
        // present since the DLSS call is f-1-i shown frames behind it (generated frames come first)
        pendN = 0;
        if (!g_shared.warpGameFg || latest < 0) return;
        k = latest;
        scale = 1.0f / (float)f;
        if (seq != fgSeqSeen) { fgSeqSeen = seq; fgIdx = 0; } else if (fgIdx < 8) fgIdx++;
        const int lf = g_shared.warpFgLag;                         // FrameWarpGameMotionFGLag: 1 generated frames first, -1 after, 0 off
        lag = lf > 0 ? (float)std::max(0, f - 1 - fgIdx) : lf < 0 ? -(float)std::min(fgIdx, f - 1) : 0.0f;
    }
    else
    {
        if (pendN == 0) return;                                    // no DLSS call since the last present (a menu, DLSS off)
        k = pend[0];
        for (int i = 1; i < pendN; i++) pend[i - 1] = pend[i];
        pendN--;
    }
    const Entry &e = ring[k];
    if (!e.mv.img || !EnsureGpu(d)) return;
    // the rendered frame before's vectors (how much the motion kept up), where they are the same kind
    const Entry &ep = ring[(k + kRing - 1) % kRing];
    const bool prevOk = ep.mv.img && ep.mv.img != e.mv.img && ep.mv.w == e.mv.w && ep.mv.h == e.mv.h && ep.mv.fmt == e.mv.fmt && !e.reset;
    const VkImageView pv = prevOk ? ep.mv.view : e.mv.view;
    // the set for this ring entry and slot: rewritten when its images were made anew (only this slot's command buffer
    // uses it, and its previous use is done: its fence was waited for before recording)
    const VkImageView dv = e.hasDepth ? e.dp.view : e.mv.view;
    // 1.0.60: the HUD capture's copies of this frame, after and before its HUD (the vectors as stand-ins without them)
    VkImageView ha = VK_NULL_HANDLE, hb = VK_NULL_HANDLE;
    bool hudLayer = false;
    const bool hud = hcv::Views(&ha, &hb, &hudLayer);
    if (!hud) { ha = e.mv.view; hb = e.mv.view; }
    if (setMv[k][slot] != e.mv.view || setDp[k][slot] != dv || setOut[k][slot] != sc->gFlowView[slot] || setPv[k][slot] != pv ||
        setHa[k][slot] != ha || setHb[k][slot] != hb)
    {
        VkDescriptorImageInfo ii[6] = { { nearest, e.mv.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                        { nearest, dv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                        { VK_NULL_HANDLE, sc->gFlowView[slot], VK_IMAGE_LAYOUT_GENERAL },
                                        { nearest, pv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                        { nearest, ha, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                        { nearest, hb, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } };
        VkWriteDescriptorSet wr[6] = {};
        for (int i = 0; i < 6; i++)
        {
            wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            wr[i].dstSet = sets[k][slot]; wr[i].dstBinding = (uint32_t)i; wr[i].descriptorCount = 1;
            wr[i].descriptorType = i != 2 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            wr[i].pImageInfo = &ii[i];
        }
        d->UpdateDescriptorSets(d->device, 6, wr, 0, nullptr);
        setMv[k][slot] = e.mv.view; setDp[k][slot] = dv; setOut[k][slot] = sc->gFlowView[slot]; setPv[k][slot] = pv;
        setHa[k][slot] = ha; setHb[k][slot] = hb;
    }
    VkImageMemoryBarrier b = ImgBarrier(sc->gFlow[slot], sc->gFlowInit[slot] ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED,
                                        VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT);
    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    GPush gp = {};
    gp.outTexel[0] = 1.0f / (float)sc->gW; gp.outTexel[1] = 1.0f / (float)sc->gH;
    gp.mvScale[0] = e.mvScale[0] * scale * g_shared.warpGameScale; gp.mvScale[1] = e.mvScale[1] * scale * g_shared.warpGameScale;
    memcpy(gp.mvMap, e.mvMap, sizeof(gp.mvMap)); memcpy(gp.dMap, e.dMap, sizeof(gp.dMap));
    gp.flags = (e.depthRev ? 1u : 0u) | (e.hasDepth ? 2u : 0u) | DilBits(DilateUsed())
             | (g_shared.warpDilAuto ? 256u : 0u) | (hud ? 512u : 0u) | (hud && hudLayer ? 1024u : 0u) | (g_shared.warpContact ? 2048u : 0u) | (g_shared.warpInterp || (g_shared.warpHalf && std::max(1, g_vkFgFactor.load()) <= 1) ? 0u : 8192u);
    gp.dilAhead = g_dilAhead.load(std::memory_order_relaxed);
    gp.mvInvalid = 3.402823466e38f;                                // DLSS has no marker for a missing vector
    gp.perRendered = scale > 0.0f ? 1.0f / scale : 1.0f;            // shown frames per rendered one: back to a whole rendered frame's motion
    gp.prevOk = prevOk ? 1.0f : 0.0f;
    d->CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pso);
    d->CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &sets[k][slot], 0, nullptr);
    d->CmdPushConstants(cb, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(gp), &gp);
    d->CmdDispatch(cb, (sc->gW + 7) / 8, (sc->gH + 7) / 8, 1);
    b = ImgBarrier(sc->gFlow[slot], VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    sc->gFlowInit[slot] = true;
    // 1.0.76 test, FrameWarpSelfTune: not with frame generation (a shown frame isn't a whole game frame on)
    if (TuneResting() && !g_shared.warpScaleChk) tuneSeq += 2;                       // a frame kept before the rest is never scored against one after it
    if (((g_shared.warpTune && !TuneResting()) || g_shared.warpScaleChk) && e.hasDepth && f == 1)
    {
        tuneSeq++;
        VkDescriptorImageInfo in6[6] = { { nearest, e.mv.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                         { nearest, dv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                         { VK_NULL_HANDLE, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL },
                                         { nearest, pv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                         { nearest, ha, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                         { nearest, hb, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } };
        TuneRecord(d, sc, slot, cb, gp, e.reset, in6);
    }
    sc->gPend[slot] = true;
    sc->gSlotDepth[slot] = e.hasDepth;
    sc->gSlotLag[slot] = lag;
    sc->gPendCut[slot] = e.reset;
}

template <int I> static int hk_Create(VkCommandBuffer cb, int feature, void *params, void **out)
{
    inside++;
    const int r = o_Create[I](cb, feature, params, out);
    inside--;
    if (r == kSuccess && out && Plaus(out) && inside == 0) OnCreate(feature, params, *out);
    return r;
}
template <int I> static int hk_Create1(VkDevice dv, VkCommandBuffer cb, int feature, void *params, void **out)
{
    inside++;
    const int r = o_Create1[I](dv, cb, feature, params, out);
    inside--;
    if (r == kSuccess && out && Plaus(out) && inside == 0) OnCreate(feature, params, *out);
    return r;
}
template <int I> static int hk_Eval(VkCommandBuffer cb, const void *h, const void *params, void *cbk)
{
    if (inside == 0) OnEval(cb, h, params);
    inside++;
    const int r = o_Eval[I](cb, h, params, cbk);
    inside--;
    return r;
}
template <int I> static int hk_EvalC(VkCommandBuffer cb, const void *h, const void *params, void *cbk)
{
    if (inside == 0) OnEval(cb, h, params);
    inside++;
    const int r = o_EvalC[I](cb, h, params, cbk);
    inside--;
    return r;
}

// Once a second from the presenter: hooks DLSS's Vulkan exports once a module with them is loaded; reports every 10 s.
// Streamline probe (Vulkan, test): what a game tags for Streamline each frame -- above all whether it hands over a
// picture without its HUD (buffer type 2), which DX uses to keep the HUD still (FrameWarpGameHud). Only
// sl.interposer.dll's slSetTag, slSetTagForFrame and slEvaluateFeature are hooked; nothing is changed. Layouts as the
// DX probe (Streamline SDK 2.x); for Vulkan the resource's native is a VkImage, state its VkImageLayout and
// nativeFormat its VkFormat. Every pointer is checked before it is read.
namespace sl
{
struct Base { void *next; uint8_t type[16]; size_t version; };
struct Res  { Base b; uint32_t type; uint32_t pad; void *native; void *mem; void *view; uint32_t state;
              uint32_t width, height, nativeFormat, mips, layers; };
struct Ext  { uint32_t top, left, width, height; };
struct Tag  { Base b; Res *res; uint32_t bufType; uint32_t lifecycle; Ext ext; };
static_assert(sizeof(Tag) == 64, "sl::ResourceTag layout");
typedef int (*PFN_SetTag)(const void *vp, const Tag *tags, uint32_t n, void *cmd);
typedef int (*PFN_SetTagForFrame)(const void *frame, const void *vp, const Tag *tags, uint32_t n, void *cmd);
typedef int (*PFN_Evaluate)(uint32_t feature, const void *frame, const Base **inputs, uint32_t n, void *cmd);
static PFN_SetTag o_SetTag; static PFN_SetTagForFrame o_SetTagForFrame; static PFN_Evaluate o_Evaluate;
static const uint8_t kTagGuid[16] = { 0xad,0x5a,0x6a,0x4c, 0x45,0xb4, 0x6c,0x49, 0x87,0xff,0x1a,0xf3,0x84,0x5b,0xe6,0x53 };
struct Stat { uint32_t calls = 0, w = 0, h = 0, fmt = 0, layout = 0, extW = 0, extH = 0, life = 0, noRes = 0, bad = 0; };
static std::mutex lk;
static std::map<uint32_t, Stat> tagsSet, tagsEval;
static std::map<uint32_t, uint32_t> evals;
static uint32_t badCalls = 0;
static bool tried = false, hooked = false;
static double winT = 0.0; static int reports = 0;

static const char *TagName(uint32_t t)
{
    switch (t)
    {
    case 0: return "depth"; case 1: return "motion vectors"; case 2: return "HUD-less colour"; case 3: return "upscaler input colour";
    case 4: return "upscaler output colour"; case 5: return "normals"; case 6: return "roughness"; case 7: return "albedo";
    case 9: return "UI colour and alpha"; case 15: return "backbuffer"; default: return nullptr;
    }
}
static const char *FeatureName(uint32_t f)
{
    switch (f)
    {
    case 0: return "DLSS"; case 1: return "NRD"; case 2: return "NIS"; case 3: return "Reflex"; case 4: return "PCL";
    case 1000: return "DLSS frame generation"; case 1001: return "DLSS ray reconstruction"; default: return nullptr;
    }
}
static void NoteOne(const Tag &tg, std::map<uint32_t, Stat> &into)
{
    if (tg.b.version > 64 || tg.bufType > 255) { badCalls++; return; }
    Stat &st = into[tg.bufType];
    st.calls++;
    st.life = tg.lifecycle;
    if (tg.ext.width) { st.extW = tg.ext.width; st.extH = tg.ext.height; }
    const Res *r = tg.res;
    if (!r) { st.noRes++; return; }
    if (!Plaus(r)) { st.bad++; return; }
    if (r->width && r->width < 32768 && r->height < 32768) { st.w = r->width; st.h = r->height; st.fmt = r->nativeFormat; st.layout = r->state; }
}
static void NoteTags(const Tag *tags, uint32_t n)
{
    std::lock_guard<std::mutex> l(lk);
    if (n == 0 || n > 64 || !Plaus(tags)) { badCalls++; return; }
    for (uint32_t i = 0; i < n; i++) NoteOne(tags[i], tagsSet);
}
static void NoteInputs(const Base **in, uint32_t n)
{
    std::lock_guard<std::mutex> l(lk);
    if (!in || n == 0 || n > 64 || !Plaus(in)) return;
    for (uint32_t i = 0; i < n; i++)
    {
        const Base *b = in[i];
        for (int depth = 0; b && depth < 8; depth++)
        {
            if (!Plaus(b)) { badCalls++; break; }
            if (memcmp(b->type, kTagGuid, 16) == 0) NoteOne(*(const Tag *)b, tagsEval);
            b = (const Base *)b->next;
        }
    }
}
static int hk_SetTag(const void *vp, const Tag *tags, uint32_t n, void *cmd) { NoteTags(tags, n); return o_SetTag(vp, tags, n, cmd); }
static int hk_SetTagForFrame(const void *frame, const void *vp, const Tag *tags, uint32_t n, void *cmd)
{ NoteTags(tags, n); return o_SetTagForFrame(frame, vp, tags, n, cmd); }
static int hk_Evaluate(uint32_t feature, const void *frame, const Base **inputs, uint32_t n, void *cmd)
{
    { std::lock_guard<std::mutex> l(lk); evals[feature]++; }
    NoteInputs(inputs, n);
    return o_Evaluate(feature, frame, inputs, n, cmd);
}
// Once a second (from gvk::Tick): hooks Streamline when it is loaded, and reports every 10 s (the first minute).
static void Tick(double t)
{
    if (!tried)
    {
        HMODULE m = GetModuleHandleA("sl.interposer.dll");
        if (!m) return;
        tried = true;
        char path[MAX_PATH] = "";
        GetModuleFileNameA(m, path, MAX_PATH);
        if (!GetProcAddress(m, "slSetTagForFrame"))
        {
            LOGI("BFI Presenter: Streamline (Vulkan): %s has no slSetTagForFrame -- not 2.x, left alone", path);
            return;
        }
        struct { const char *name; void *hook; void **orig; } fns[] = {
            { "slSetTag", (void *)&hk_SetTag, (void **)&o_SetTag },
            { "slSetTagForFrame", (void *)&hk_SetTagForFrame, (void **)&o_SetTagForFrame },
            { "slEvaluateFeature", (void *)&hk_Evaluate, (void **)&o_Evaluate },
        };
        char list[400] = "";
        for (auto &f : fns)
        {
            void *p = (void *)GetProcAddress(m, f.name);
            char why[96] = "not exported";
            void *orig = p ? InlineHook64(p, f.hook, why, sizeof(why)) : nullptr;
            if (orig) { *f.orig = orig; hooked = true; }
            char one[160];
            snprintf(one, sizeof(one), "%s%s %s%s%s", list[0] ? "; " : "", f.name, orig ? "hooked" : "not hooked", orig ? "" : " -- ", orig ? "" : why);
            strncat(list, one, sizeof(list) - strlen(list) - 1);
        }
        LOGI("BFI Presenter: Streamline probe (Vulkan, test): %s: %s", path, list);
        winT = t;
        return;
    }
    if (!hooked || reports >= 6 || t - winT < 10.0) return;
    std::map<uint32_t, Stat> ts, te; std::map<uint32_t, uint32_t> ev; uint32_t bad;
    {
        std::lock_guard<std::mutex> l(lk);
        ts.swap(tagsSet); te.swap(tagsEval); ev.swap(evals); bad = badCalls; badCalls = 0;
    }
    const double secs = t - winT;
    winT = t;
    reports++;
    bool hudLess = false;
    auto list = [&](std::map<uint32_t, Stat> &m, const char *from) {
        for (auto &kv : m)
        {
            const Stat &st = kv.second;
            if (kv.first == 2) hudLess = true;
            const char *nm = TagName(kv.first);
            char nb[24]; snprintf(nb, sizeof(nb), "type %u", kv.first);
            LOGI("BFI Presenter: Streamline probe: %s tag %s %.0f/s: %ux%u format %u layout %u, used %ux%u, lifecycle %u [no resource %u, unreadable %u]",
                 from, nm ? nm : nb, st.calls / secs, st.w, st.h, st.fmt, st.layout, st.extW, st.extH, st.life, st.noRes, st.bad);
        }
    };
    list(ts, "slSetTag");
    list(te, "slEvaluateFeature");
    char evs[300] = "";
    for (auto &kv : ev)
    {
        char one[80]; const char *nm = FeatureName(kv.first);
        snprintf(one, sizeof(one), "%s%s%s %.0f/s", evs[0] ? ", " : "", nm ? nm : "feature ", nm ? "" : std::to_string(kv.first).c_str(), kv.second / secs);
        strncat(evs, one, sizeof(evs) - strlen(evs) - 1);
    }
    LOGI("BFI Presenter: Streamline probe: last %.0f s: %u buffer types tagged, %u in evaluate calls, %u unreadable | evaluated: %s | HUD-less picture: %s",
         secs, (unsigned)ts.size(), (unsigned)te.size(), bad, evs[0] ? evs : "none", hudLess ? "yes" : "no");
}
} // namespace sl

static void Tick(double t)
{
    if (!g_shared.frameWarp || !g_shared.warpGame) return;      // nothing hooked until frame warp with the game's motion is on
    sl::Tick(t);      // nothing hooked until frame warp with the game's motion is on
    static const char *mods[2] = { "nvngx.dll", "_nvngx.dll" };
    for (int i = 0; i < 2; i++)
    {
        if (tried[i]) continue;
        HMODULE m = GetModuleHandleA(mods[i]);
        if (!m) continue;
        tried[i] = true;
        if (!g_shared.dlssHooks) { LOGI("BFI Presenter: %s found, not hooked (DlssHooks=0)", mods[i]); continue; }
        void *fC = (void *)GetProcAddress(m, "NVSDK_NGX_VULKAN_CreateFeature");
        void *fC1 = (void *)GetProcAddress(m, "NVSDK_NGX_VULKAN_CreateFeature1");
        void *fE = (void *)GetProcAddress(m, "NVSDK_NGX_VULKAN_EvaluateFeature");
        void *fEC = (void *)GetProcAddress(m, "NVSDK_NGX_VULKAN_EvaluateFeature_C");
        if (!fE && !fEC) { LOGI("BFI Presenter: %s has no Vulkan DLSS calls -- not hooked", mods[i]); continue; }
        struct { const char *name; void *fn; void *hook; void **orig; } fns[4] = {
            { "CreateFeature", fC, i ? (void *)&hk_Create<1> : (void *)&hk_Create<0>, (void **)&o_Create[i] },
            { "CreateFeature1", fC1, i ? (void *)&hk_Create1<1> : (void *)&hk_Create1<0>, (void **)&o_Create1[i] },
            { "EvaluateFeature", fE, i ? (void *)&hk_Eval<1> : (void *)&hk_Eval<0>, (void **)&o_Eval[i] },
            { "EvaluateFeature_C", fEC, i ? (void *)&hk_EvalC<1> : (void *)&hk_EvalC<0>, (void **)&o_EvalC[i] },
        };
        char list[480] = "";
        for (auto &fn : fns)
        {
            char why[96] = "not exported";
            void *orig = fn.fn ? InlineHook64(fn.fn, fn.hook, why, sizeof(why)) : nullptr;
            if (orig) { *fn.orig = orig; hooked = true; }
            char one[160];
            snprintf(one, sizeof(one), "%s%s %s%s%s", list[0] ? "; " : "", fn.name, orig ? "hooked" : "not hooked", orig ? "" : " -- ", orig ? "" : why);
            strncat(list, one, sizeof(list) - strlen(list) - 1);
        }
        char path[MAX_PATH] = "";
        GetModuleFileNameA(m, path, MAX_PATH);
        LOGI("BFI Presenter: DLSS (Vulkan): %s: %s", path, list);
        if (!winT) winT = t;
    }
    if (!hooked || reports >= 30 || t - winT < 10.0) return;
    uint32_t e, u, nm, o, bd, sd;
    {
        std::lock_guard<std::mutex> l(lk);
        e = nEval; u = nUsed; nm = nNoMv; o = nOther; bd = nBad; sd = nSide;
        nEval = nUsed = nNoMv = nOther = nBad = nSide = 0;
    }
    const double secs = t - winT;
    winT = t;
    if (!e) return;
    reports++;
    LOGI("BFI Presenter: DLSS (Vulkan): last %.0f s: %.0f calls/s, used %.0f/s, smaller views %.0f/s, other features %.0f/s, without vectors %.0f/s, "
         "not usable %.0f/s", secs, e / secs, u / secs, sd / secs, o / secs, nm / secs, bd / secs);
}
static int State() { return state.load(); }
// No frame warp: a cutscene letterboxed through DLSS (after full-screen output this session, for at most 10 minutes).
static bool Letterboxed()
{
    if (!lbOn.load() || Now() - lbT.load() >= 1.0 || !lbFullSeen.load()) return false;
    if (Now() - lbStartT.load() < 600.0) return true;
    static double loggedFor = -1.0;
    if (loggedFor != lbStartT.load())
    {
        loggedFor = lbStartT.load();
        LOGI("BFI Presenter: frame warp: letterboxed for over 10 minutes -- taken as play, not a cutscene; frame warp works again");
    }
    return false;
}
#else
static void AtPresent(DeviceData *, Swapchain *, uint32_t, VkCommandBuffer) {}
static void TuneTextNow(char *w, size_t n) { if (n) w[0] = 0; }
static void ScaleTextNow(char *w, size_t n) { if (n) w[0] = 0; }
static void Tick(double) {}
static int State() { return 0; }
static bool Letterboxed() { return false; }
#endif
} // namespace gvk

static VkResult GameFrame(Swapchain *sc, VkQueue queue, uint32_t nWait, const VkSemaphore *waits, uint32_t imageIndex,
                          uint64_t presentId, VkSemaphore chainSignal)
{
    DeviceData *d = sc->d;
    VkDevice dev = d->device;
    std::lock_guard<std::mutex> gl(sc->submitLock);
    const int st = sc->status.load();
    if (st != VK_SUCCESS || sc->retired.load() || imageIndex >= sc->nVirt)
    {
        ConsumeWaits(d, queue, nWait, waits);
        return st != VK_SUCCESS ? (VkResult)st : VK_ERROR_OUT_OF_DATE_KHR;
    }
    if (!sc->running.load() && !sc->failed.load()) StartPresenter(sc);

    uint32_t fam = QueueFamilyOf(queue);
    if (fam == UINT32_MAX) fam = d->family;
    CopyCmds *cc = GetCopyCmds(sc, fam);
    if (!cc)
    {
        LOGE("BFI Presenter: no command pool for queue family %u", fam);
        ConsumeWaits(d, queue, nWait, waits);
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }

    // Staging slot: the oldest one the presenter is neither showing nor still
    // reading, and whose previous copy is done.
    int slot = -1;
    const double t0 = Now();
    for (;;)
    {
        {
            std::lock_guard<std::mutex> l(sc->lock);
            const uint64_t pdone = sc->presDoneSub.load();
            uint64_t bestId = ~0ull;
            for (uint32_t i = 0; i < kStage; i++)
            {
                if ((int)i == sc->presCurSlot || (int)i == sc->presCurSlot2 || (int)i == sc->presPrevSlot || sc->slotReadSub[i] > pdone) continue;
                if (sc->stageId[i] < bestId) { slot = (int)i; bestId = sc->stageId[i]; }
            }
            if (slot >= 0) { sc->stageId[slot] = 0; sc->copyDone[slot] = false; }   // being rewritten: not selectable
        }
        if (slot >= 0 || Now() - t0 > 0.2) break;
        SleepSec(0.0005);
    }
    if (slot < 0)
    {
        // presenter stuck: take any slot that is not on screen
        sc->slotWaits.fetch_add(1);
        std::lock_guard<std::mutex> l(sc->lock);
        slot = (sc->presCurSlot + 1) % (int)kStage;
        while (slot == sc->presCurSlot2 || slot == sc->presPrevSlot || slot == sc->presCurSlot) slot = (slot + 1) % (int)kStage;
        sc->stageId[slot] = 0;
        sc->copyDone[slot] = false;
    }
    else if (Now() - t0 > 0.0005) sc->slotWaits.fetch_add(1);
    if (sc->copySubmitted[slot]) d->WaitForFences(dev, 1, &sc->copyFence[slot], VK_TRUE, 1000000000ull);
    {
        std::lock_guard<std::mutex> l(sc->lock);
        sc->copySubmitted[slot] = false;
        d->ResetFences(dev, 1, &sc->copyFence[slot]);
    }

    VkCommandBuffer cb = cc->cmd[slot];
    d->ResetCommandBuffer(cb, 0);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    d->BeginCommandBuffer(cb, &bi);
    VkImageMemoryBarrier br[2] = {
        ImgBarrier(sc->virt[imageIndex], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0, VK_ACCESS_TRANSFER_READ_BIT),
        ImgBarrier(sc->stage[slot], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT) };
    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, br);
    VkImageCopy ic = {};
    ic.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    ic.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    ic.extent = { sc->extent.width, sc->extent.height, 1 };
    d->CmdCopyImage(cb, sc->virt[imageIndex], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sc->stage[slot],
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &ic);
    br[0] = ImgBarrier(sc->virt[imageIndex], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_READ_BIT, 0);
    br[1] = ImgBarrier(sc->stage[slot], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_ACCESS_TRANSFER_WRITE_BIT, 0);   // the presenter reads it after the copy fence
    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 2, br);
    // FrameWarpStillBeforeEffects: this frame from before ReShade's effects, into the slot's own image
    {
        const bool pc = sc->preCaptured.exchange(false), pw = sc->preCapturedWin.exchange(false);
        bool preOk = false;
        if (pc && sc->pre[slot] && sc->clean && g_shared.warpStillPre)
        {
            VkImageMemoryBarrier pb = ImgBarrier(sc->pre[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
            d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &pb);
            d->CmdCopyImage(cb, sc->clean, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sc->pre[slot], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &ic);
            pb = ImgBarrier(sc->pre[slot], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, 0);
            d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &pb);
            preOk = true;
        }
        sc->preOk[slot] = preOk; sc->preWin[slot] = preOk && pw;
    }
    gvk::AtPresent(d, sc, (uint32_t)slot, cb);       // frame warp: the game's own motion for this frame
    hcv::AtPresent(sc->extent);                       // the HUD capture: a new frame
    crtvk::CopyAtPresent(d, sc, cb, (uint32_t)slot);  // CRT hand-off: this frame's halation and glow
    d->EndCommandBuffer(cb);

    std::vector<VkPipelineStageFlags> stg(nWait, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkSemaphore sig[2] = { sc->virtSem[imageIndex], chainSignal };
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.waitSemaphoreCount = nWait;
    si.pWaitSemaphores = waits;
    si.pWaitDstStageMask = stg.data();
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cb;
    si.signalSemaphoreCount = chainSignal ? 2 : 1;
    si.pSignalSemaphores = sig;
    VkResult r;
    {
        std::unique_lock<std::recursive_mutex> l(d->qlock, std::defer_lock);
        if (IsOurQueue(d, queue)) l.lock();
        r = d->QueueSubmit(queue, 1, &si, sc->copyFence[slot]);
    }
    if (r != VK_SUCCESS)
    {
        LOGE("BFI Presenter: frame copy submit failed (%d)", (int)r);
        return r;
    }
    uint64_t id;
    {
        std::lock_guard<std::mutex> l(sc->lock);
        sc->copySubmitted[slot] = true;
        id = ++sc->frameId;
        sc->stageId[slot] = id;
        sc->gSlotId[slot] = sc->gPend[slot] ? id : 0;
        if (sc->gPend[slot] && sc->gPendCut[slot]) sc->gCutId = id;
        sc->stageTime[slot] = Now();
        sc->stagePresentId[slot] = presentId;
        sc->recentId[id % 8] = id;
        sc->recentSlot[id % 8] = slot;
        sc->virtPending[imageIndex] = true;
        sc->lrSlot[id % kLr] = slot;
    }
    {
        const double nowT = Now();
        if (sc->lastStageT > 0.0)
        {
            const long long g = (long long)((nowT - sc->lastStageT) * 1e6);
            long long cur = sc->gapMaxUs.load();
            while (g > cur && !sc->gapMaxUs.compare_exchange_weak(cur, g)) {}
        }
        sc->lastStageT = nowT;
    }
    sc->lrStaged.store(id);
    sc->lrCv.notify_one();
    sc->staged.fetch_add(1);
    Osd::FramePush(Now());
    if (!sc->firstFrameLogged) { sc->firstFrameLogged = true; LOGI("BFI Presenter: first game frame received"); }

    // Latency limit: before the game starts its next frame, the frame from
    // MaxFramesAhead frames ago must be finished on the GPU.
    // With the Reflex frame limit pacing frame generation, the game's presents are not held: frame generation
    // paces its own frames, and holding them (frames ahead, the Refresh cap's release) let a backlog build up in
    // Indiana Jones (frame start -> GPU done ~120 ms at 20 rendered fps against ~30 ms at 40).
    const bool rfxPaced = g_vkSleepLimitUs.load() > 0;
    const int ahead = (rfxPaced && g_vkFgFactor.load() > 1) ? 0 : sc->maxAhead.load();   // without frame generation as at the cap
    if (ahead > 0 && id > (uint64_t)ahead)
    {
        const uint64_t need = id - (uint64_t)ahead;
        int ns = -1;
        {
            std::lock_guard<std::mutex> l(sc->lock);
            if (sc->recentId[need % 8] == need)
            {
                const int k = sc->recentSlot[need % 8];
                if (sc->stageId[k] == need && sc->copySubmitted[k]) ns = k;
            }
        }
        if (ns >= 0) d->WaitForFences(dev, 1, &sc->copyFence[ns], VK_TRUE, 250000000ull);
    }
    // Frame cap: release the game every 1, 2 or 4 refreshes, counted against
    // the presenter's refreshes so it stays in step with the strobe.
    int cap, pacingLL, capPer;
    float capFpsNow = 0.0f;
    {
        std::lock_guard<std::mutex> l(g_cfgLock);
        cap = g_shared.gameCap;
        capFpsNow = g_shared.capFps;
        if (g_shared.capFpsAuto && g_autoFps.load() > 0.0f) capFpsNow = g_autoFps.load();
        if (cap == 6 && g_shared.capFpsAuto && g_autoTop.load()) cap = 4;   // t15: at the strobe rate, the cap that is in step with it
        if (cap == 6 && g_status.fgActive) cap = 1;   // 1.0.73: the frame rate cap stands aside with frame generation (as the DX add-on)
        if (g_shared.autoCap && cap == 1 && sc->autoCapDown.load() && g_shared.enabled && g_shared.frames >= 2) cap = 4;
        pacingLL = g_shared.pacingMode;
        capPer = CapPeriod(cap, g_shared.frames, g_shared.capDivisor);
    }
    // Lowest latency, and Smooth with a frame cap: the game's present counts
    // as done once it is handed over, not when the strobe takes it. Completing
    // present waits only at the 60 Hz picks held DXVK and other present-wait
    // games at 60 fps; with a cap on, the cap paces the game anyway (DX12
    // add-on v0.64 / v0.79: Smooth at the Refresh cap cost God of War ~25 fps).
    if ((pacingLL || cap >= 1) && presentId)
    {
        {
            std::lock_guard<std::mutex> l(sc->presIdLock);
            if (presentId > sc->shownPresentId.load()) sc->shownPresentId.store(presentId);
        }
        sc->presIdCv.notify_all();
    }
    const uint64_t per = cap >= 1 ? (uint64_t)std::max(0, capPer) : 0;
    if (per && sc->running.load() && !rfxPaced) CapWait(sc, per);
    if (cap == 6 && sc->running.load() && !rfxPaced)
    {
        const double held = FpsCapWait(capFpsNow, g_vkSleepGrid.load() ? sc : nullptr);
        sc->capWaitUs.fetch_add((long long)(held * 1e6));      // headroom for automatic frames ahead
        sc->capWaits.fetch_add(1);
    }
    const int st2 = sc->status.load();
    if (st2 != VK_SUCCESS) return (VkResult)st2;
    return sc->suboptimal.load() ? VK_SUBOPTIMAL_KHR : VK_SUCCESS;
}

static VkResult AcquireVirtual(Swapchain *sc, VkSemaphore sem, VkFence fence, uint32_t *pIndex)
{
    DeviceData *d = sc->d;
    const int st = sc->status.load();
    if (sc->retired.load()) return VK_ERROR_OUT_OF_DATE_KHR;
    if (st != VK_SUCCESS) return (VkResult)st;
    uint32_t i;
    bool pending;
    {
        std::lock_guard<std::mutex> l(sc->lock);
        i = sc->nextVirt;
        sc->nextVirt = (i + 1) % sc->nVirt;
        pending = sc->virtPending[i];
        sc->virtPending[i] = false;
    }
    if (pending || sem || fence)
    {
        // The image is free once the copy out of its last present is done:
        // wait for that on the GPU, then signal what the game passed in.
        VkPipelineStageFlags ws = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        si.waitSemaphoreCount = pending ? 1 : 0;
        si.pWaitSemaphores = &sc->virtSem[i];
        si.pWaitDstStageMask = &ws;
        si.signalSemaphoreCount = sem ? 1 : 0;
        si.pSignalSemaphores = &sem;
        VkResult r;
        {
            std::lock_guard<std::recursive_mutex> l(d->qlock);
            r = d->QueueSubmit(d->queue, 1, &si, fence);
        }
        if (r != VK_SUCCESS) return r;
    }
    *pIndex = i;
    return sc->suboptimal.load() ? VK_SUBOPTIMAL_KHR : VK_SUCCESS;
}

// ---------------------------------------------------------------- swap chain create / destroy
static void DestroySCResources(Swapchain *sc)
{
    DeviceData *d = sc->d;
    VkDevice dev = d->device;
    StopPresenter(sc);
    for (uint32_t i = 0; i < kStage; i++)
        if (sc->copySubmitted[i]) d->WaitForFences(dev, 1, &sc->copyFence[i], VK_TRUE, 1000000000ull);
    {
        std::lock_guard<std::recursive_mutex> l(d->qlock);
        d->QueueWaitIdle(d->queue);
    }
    if (d->rtQueue)
    {
        std::lock_guard<std::mutex> l(d->rtLock);
        d->QueueWaitIdle(d->rtQueue);
    }
    for (auto &kv : sc->copyCmds) d->DestroyCommandPool(dev, kv.second.pool, nullptr);
    sc->copyCmds.clear();
    if (sc->clean) d->DestroyImage(dev, sc->clean, nullptr);
    if (sc->cleanMem) d->FreeMemory(dev, sc->cleanMem, nullptr);
    sc->clean = VK_NULL_HANDLE; sc->cleanMem = VK_NULL_HANDLE; sc->preCaptured = false;
    crtvk::DestroySlots(d, sc);
    sc->crtCurFailed = false;
    for (uint32_t i = 0; i < kStage; i++)
    {
        if (sc->stageView[i]) d->DestroyImageView(dev, sc->stageView[i], nullptr);
        if (sc->stage[i]) d->DestroyImage(dev, sc->stage[i], nullptr);
        if (sc->stageMem[i]) d->FreeMemory(dev, sc->stageMem[i], nullptr);
        if (sc->copyFence[i]) d->DestroyFence(dev, sc->copyFence[i], nullptr);
        sc->stageView[i] = VK_NULL_HANDLE; sc->stage[i] = VK_NULL_HANDLE; sc->stageMem[i] = VK_NULL_HANDLE; sc->copyFence[i] = VK_NULL_HANDLE;
        if (sc->preView[i]) d->DestroyImageView(dev, sc->preView[i], nullptr);
        if (sc->pre[i]) d->DestroyImage(dev, sc->pre[i], nullptr);
        if (sc->preMem[i]) d->FreeMemory(dev, sc->preMem[i], nullptr);
        sc->preView[i] = VK_NULL_HANDLE; sc->pre[i] = VK_NULL_HANDLE; sc->preMem[i] = VK_NULL_HANDLE; sc->preOk[i] = false;
        if (sc->gFlowView[i]) d->DestroyImageView(dev, sc->gFlowView[i], nullptr);
        if (sc->gFlow[i]) d->DestroyImage(dev, sc->gFlow[i], nullptr);
        if (sc->gFlowMem[i]) d->FreeMemory(dev, sc->gFlowMem[i], nullptr);
        sc->gFlowView[i] = VK_NULL_HANDLE; sc->gFlow[i] = VK_NULL_HANDLE; sc->gFlowMem[i] = VK_NULL_HANDLE;
        sc->gFlowInit[i] = false; sc->gSlotId[i] = 0; sc->gPend[i] = false;
    }
    for (uint32_t i = 0; i < kMaxImg; i++)
    {
        if (sc->virt[i]) d->DestroyImage(dev, sc->virt[i], nullptr);
        if (sc->virtMem[i]) d->FreeMemory(dev, sc->virtMem[i], nullptr);
        if (sc->virtSem[i]) d->DestroySemaphore(dev, sc->virtSem[i], nullptr);
        sc->virt[i] = VK_NULL_HANDLE; sc->virtMem[i] = VK_NULL_HANDLE; sc->virtSem[i] = VK_NULL_HANDLE;
    }
}

// Builds the stand-in images and staging ring for a real swap chain that has
// just been created. Returns false (and leaves nothing behind) on failure.
static bool BuildSC(Swapchain *sc, const VkSwapchainCreateInfoKHR *ci)
{
    DeviceData *d = sc->d;
    VkDevice dev = d->device;
    uint32_t n = 0;
    if (d->GetSwapchainImagesKHR(dev, sc->real, &n, nullptr) != VK_SUCCESS || n == 0) return false;
    sc->nReal = std::min(n, kMaxImg);
    if (n > kMaxImg) { LOGE("BFI Presenter: real swap chain has %u images (max %u)", n, kMaxImg); return false; }
    if (d->GetSwapchainImagesKHR(dev, sc->real, &n, sc->realImg) != VK_SUCCESS) return false;

    // Stand-in images: what the game asked for, plus copy-out.
    const VkImageFormatListCreateInfo *fl = nullptr;
    for (const VkBaseInStructure *p = (const VkBaseInStructure *)ci->pNext; p; p = p->pNext)
        if (p->sType == VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO) fl = (const VkImageFormatListCreateInfo *)p;
    VkImageFormatListCreateInfo flc = {};
    VkImageCreateInfo ici = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    if (ci->flags & VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR)
    {
        ici.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
        if (fl) { flc = *fl; flc.pNext = nullptr; ici.pNext = &flc; }
    }
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = ci->imageFormat;
    ici.extent = { ci->imageExtent.width, ci->imageExtent.height, 1 };
    ici.mipLevels = 1;
    ici.arrayLayers = std::max(ci->imageArrayLayers, 1u);
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = ci->imageUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    ici.sharingMode = ci->imageSharingMode;
    ici.queueFamilyIndexCount = ci->imageSharingMode == VK_SHARING_MODE_CONCURRENT ? ci->queueFamilyIndexCount : 0;
    ici.pQueueFamilyIndices = ci->imageSharingMode == VK_SHARING_MODE_CONCURRENT ? ci->pQueueFamilyIndices : nullptr;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    sc->nVirt = Clamp(ci->minImageCount, 2u, kMaxImg);
    VkSemaphoreCreateInfo sci = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    bool ok = true;
    for (uint32_t i = 0; ok && i < sc->nVirt; i++)
    {
        ok = CreateImageMem(d, ici, &sc->virt[i], &sc->virtMem[i]);
        ok = ok && d->CreateSemaphore(dev, &sci, nullptr, &sc->virtSem[i]) == VK_SUCCESS;
    }
    if (!ok) { LOGE("BFI Presenter: could not create the stand-in images (usage 0x%X)", (unsigned)ici.usage); DestroySCResources(sc); return false; }

    // Staging ring: sampled by the presenter's queue, written on the game's.
    VkImageCreateInfo sti = ici;
    sti.pNext = nullptr;
    sti.flags = 0;
    sti.arrayLayers = 1;
    sti.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    sti.sharingMode = d->families.size() > 1 ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;
    sti.queueFamilyIndexCount = d->families.size() > 1 ? (uint32_t)d->families.size() : 0;
    sti.pQueueFamilyIndices = d->families.size() > 1 ? d->families.data() : nullptr;
    VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    for (uint32_t i = 0; ok && i < kStage; i++)
    {
        ok = CreateImageMem(d, sti, &sc->stage[i], &sc->stageMem[i]);
        VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        vci.image = sc->stage[i];
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = ci->imageFormat;
        vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        ok = ok && d->CreateImageView(dev, &vci, nullptr, &sc->stageView[i]) == VK_SUCCESS;
        ok = ok && d->CreateFence(dev, &fci, nullptr, &sc->copyFence[i]) == VK_SUCCESS;
    }
    if (!ok) { LOGE("BFI Presenter: could not create the staging images"); DestroySCResources(sc); return false; }
    // FrameWarpStillBeforeEffects: one more image per slot and one for the capture (optional: without them the still test
    // reads the finished frames)
    if (g_shared.frameWarp && g_shared.warpStillPre)
    {
        bool pok = CreateImageMem(d, sti, &sc->clean, &sc->cleanMem);
        for (uint32_t i = 0; pok && i < kStage; i++)
        {
            pok = CreateImageMem(d, sti, &sc->pre[i], &sc->preMem[i]);
            VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
            vci.image = sc->pre[i];
            vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vci.format = ci->imageFormat;
            vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            pok = pok && d->CreateImageView(dev, &vci, nullptr, &sc->preView[i]) == VK_SUCCESS;
        }
        if (!pok)
        {
            for (uint32_t i = 0; i < kStage; i++)
            {
                if (sc->preView[i]) d->DestroyImageView(dev, sc->preView[i], nullptr);
                if (sc->pre[i]) d->DestroyImage(dev, sc->pre[i], nullptr);
                if (sc->preMem[i]) d->FreeMemory(dev, sc->preMem[i], nullptr);
                sc->preView[i] = VK_NULL_HANDLE; sc->pre[i] = VK_NULL_HANDLE; sc->preMem[i] = VK_NULL_HANDLE;
            }
            if (sc->clean) d->DestroyImage(dev, sc->clean, nullptr);
            if (sc->cleanMem) d->FreeMemory(dev, sc->cleanMem, nullptr);
            sc->clean = VK_NULL_HANDLE; sc->cleanMem = VK_NULL_HANDLE;
            LOGW("BFI Presenter: frame warp: the images for the frame from before ReShade's effects could not be made -- the finished frame is used");
        }
    }
    // Frame warp with the game's own motion: a motion texture per staging slot at half the frame's size (rgba16f,
    // written by a compute pass at the game's present, sampled by the presenter). Optional: without them the measured
    // motion is used.
    {
        sc->gW = (sc->extent.width + 1) / 2; sc->gH = (sc->extent.height + 1) / 2;
        VkImageCreateInfo gi = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
        gi.imageType = VK_IMAGE_TYPE_2D;
        gi.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        gi.extent = { sc->gW, sc->gH, 1 };
        gi.mipLevels = 1; gi.arrayLayers = 1; gi.samples = VK_SAMPLE_COUNT_1_BIT; gi.tiling = VK_IMAGE_TILING_OPTIMAL;
        gi.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        gi.sharingMode = sti.sharingMode; gi.queueFamilyIndexCount = sti.queueFamilyIndexCount; gi.pQueueFamilyIndices = sti.pQueueFamilyIndices;
        bool gok = true;
        for (uint32_t i = 0; gok && i < kStage; i++)
        {
            gok = CreateImageMem(d, gi, &sc->gFlow[i], &sc->gFlowMem[i]);
            VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
            vci.image = sc->gFlow[i];
            vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
            vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            gok = gok && d->CreateImageView(dev, &vci, nullptr, &sc->gFlowView[i]) == VK_SUCCESS;
            sc->gFlowInit[i] = false; sc->gSlotId[i] = 0; sc->gPend[i] = false;
        }
        if (!gok)
        {
            LOGW("BFI Presenter: frame warp, the game's own motion: its motion textures could not be made -- the measured motion is used");
            for (uint32_t i = 0; i < kStage; i++)
            {
                if (sc->gFlowView[i]) d->DestroyImageView(dev, sc->gFlowView[i], nullptr);
                if (sc->gFlow[i]) d->DestroyImage(dev, sc->gFlow[i], nullptr);
                if (sc->gFlowMem[i]) d->FreeMemory(dev, sc->gFlowMem[i], nullptr);
                sc->gFlowView[i] = VK_NULL_HANDLE; sc->gFlow[i] = VK_NULL_HANDLE; sc->gFlowMem[i] = VK_NULL_HANDLE;
            }
        }
    }

    // Initial layouts: stand-ins as if presented, staging as shader input.
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pci.queueFamilyIndex = d->family;
    ok = d->CreateCommandPool(dev, &pci, nullptr, &pool) == VK_SUCCESS;
    VkCommandBufferAllocateInfo cai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    cai.commandPool = pool;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 1;
    ok = ok && d->AllocateCommandBuffers(dev, &cai, &cb) == VK_SUCCESS;
    if (ok)
    {
        if (d->setLoaderData) d->setLoaderData(dev, cb);
        VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        d->BeginCommandBuffer(cb, &bi);
        std::vector<VkImageMemoryBarrier> b;
        for (uint32_t i = 0; i < sc->nVirt; i++)
        {
            VkImageMemoryBarrier x = ImgBarrier(sc->virt[i], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, 0, 0);
            x.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
            b.push_back(x);
        }
        for (uint32_t i = 0; i < kStage; i++)
            b.push_back(ImgBarrier(sc->stage[i], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, 0));
        for (uint32_t i = 0; i < kStage; i++)
            if (sc->pre[i]) b.push_back(ImgBarrier(sc->pre[i], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, 0));
        if (sc->clean) b.push_back(ImgBarrier(sc->clean, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0, 0));
        d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr,
                              (uint32_t)b.size(), b.data());
        d->EndCommandBuffer(cb);
        VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb;
        std::lock_guard<std::recursive_mutex> l(d->qlock);
        ok = d->QueueSubmit(d->queue, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS;
        d->QueueWaitIdle(d->queue);
    }
    if (pool) d->DestroyCommandPool(dev, pool, nullptr);
    if (!ok) { LOGE("BFI Presenter: could not prepare the swap chain images"); DestroySCResources(sc); return false; }
    return true;
}

// The real swap chain gets the game's extension structures we know are safe
// with the presenter's own settings. Present-mode lists (swapchain
// maintenance1, used by DXVK) are dropped: the presenter always uses FIFO,
// which such a list need not contain.
struct ChainCopy
{
    std::vector<std::vector<uint8_t>> mem;
    const void *head = nullptr;
};
static void FilterSwapchainChain(const void *pNext, ChainCopy &out, bool dropFormatList, bool dropFse = false)
{
    VkBaseOutStructure *last = nullptr;
    for (const VkBaseInStructure *p = (const VkBaseInStructure *)pNext; p; p = p->pNext)
    {
        size_t sz = 0;
        switch ((int)p->sType)
        {
        case VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO: sz = dropFormatList ? 0 : sizeof(VkImageFormatListCreateInfo); break;
        case VK_STRUCTURE_TYPE_SWAPCHAIN_COUNTER_CREATE_INFO_EXT: sz = sizeof(VkSwapchainCounterCreateInfoEXT); break;
        case VK_STRUCTURE_TYPE_SWAPCHAIN_LATENCY_CREATE_INFO_NV: sz = sizeof(VkSwapchainLatencyCreateInfoNV); break;
        case VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_SCALING_CREATE_INFO_EXT: sz = sizeof(VkSwapchainPresentScalingCreateInfoEXT); break;
        case VK_STRUCTURE_TYPE_DEVICE_GROUP_SWAPCHAIN_CREATE_INFO_KHR: sz = sizeof(VkDeviceGroupSwapchainCreateInfoKHR); break;
        case VK_STRUCTURE_TYPE_SWAPCHAIN_DISPLAY_NATIVE_HDR_CREATE_INFO_AMD: sz = sizeof(VkSwapchainDisplayNativeHdrCreateInfoAMD); break;
#ifdef _WIN32
        case VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT: sz = dropFse ? 0 : sizeof(VkSurfaceFullScreenExclusiveInfoEXT); break;
        case VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_WIN32_INFO_EXT: sz = dropFse ? 0 : sizeof(VkSurfaceFullScreenExclusiveWin32InfoEXT); break;
#endif
        default:
            LOGI("BFI Presenter: swap chain extension structure %d not passed to the real swap chain", (int)p->sType);
            continue;
        }
        if (!sz) continue;
        out.mem.emplace_back(sz);
        memcpy(out.mem.back().data(), p, sz);
        VkBaseOutStructure *c = (VkBaseOutStructure *)out.mem.back().data();
        c->pNext = nullptr;
        if (last) last->pNext = c; else out.head = c;
        last = c;
    }
}

static VKAPI_ATTR VkResult VKAPI_CALL Bfi_CreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR *ci,
                                                             const VkAllocationCallbacks *alloc, VkSwapchainKHR *out)
{
    DeviceData *d = GetDev(Key(device));
    if (!d) return VK_ERROR_INITIALIZATION_FAILED;
    Swapchain *old = ci->oldSwapchain ? GetSC(ci->oldSwapchain) : nullptr;
    if (old)
    {
        // The old one retires: its presenter stops now (the game destroys it later).
        old->retired.store(true);
        StopPresenter(old);
        LOGI("BFI Presenter: swap chain replaced by the game -- presenter for the old one stopped");
    }
    if (!g_active || !d->ok || !d->queue)
        return d->CreateSwapchainKHR(device, ci, alloc, out);

    InstanceData *inst = d->inst;
    VkBool32 sup = VK_FALSE;
    if (inst->GetPhysicalDeviceSurfaceSupportKHR)
        inst->GetPhysicalDeviceSurfaceSupportKHR(d->phys, d->family, ci->surface, &sup);
    VkSurfaceCapabilitiesKHR caps = {};
    if (!sup || !inst->GetPhysicalDeviceSurfaceCapabilitiesKHR ||
        inst->GetPhysicalDeviceSurfaceCapabilitiesKHR(d->phys, ci->surface, &caps) != VK_SUCCESS)
    {
        LOGW("BFI Presenter: the presenter's queue family %u can't present to this surface -- swap chain not managed", d->family);
        SetReason(0, "Not managed: the presenter's queue can't present to the game's window.");
        return d->CreateSwapchainKHR(device, ci, alloc, out);
    }
    Settings s;
    {
        std::lock_guard<std::mutex> l(g_cfgLock);
        s = g_shared;
    }
    VkSwapchainCreateInfoKHR rci = *ci;
    uint32_t want = std::max((uint32_t)s.presBuffers, caps.minImageCount);
    if (caps.maxImageCount) want = std::min(want, caps.maxImageCount);
    rci.minImageCount = want;
    rci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    if (g_dumpFrames) rci.imageUsage |= caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    rci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    rci.queueFamilyIndexCount = 0;
    rci.pQueueFamilyIndices = nullptr;
    // Realtime queue: it presents itself where its family can; otherwise the presenter queue presents after it, and
    // the images are shared by both families.
    bool rtPresent = false;
    const uint32_t rtFams[2] = { d->family, d->rtFamily };
    if (d->rtQueue)
    {
        VkBool32 rs = VK_FALSE;
        inst->GetPhysicalDeviceSurfaceSupportKHR(d->phys, d->rtFamily, ci->surface, &rs);
        rtPresent = rs == VK_TRUE;
        if (!rtPresent)
        {
            rci.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
            rci.queueFamilyIndexCount = 2;
            rci.pQueueFamilyIndices = rtFams;
        }
        LOGI("BFI Presenter: realtime queue %s", rtPresent ? "presents itself" : "can't present here -- the presenter's graphics queue presents after it");
    }
    rci.presentMode = VK_PRESENT_MODE_FIFO_KHR;          // the presenter paces to vblank itself
    rci.oldSwapchain = old ? old->real : ci->oldSwapchain;
    // SDR game on an HDR display: present HDR10, so the lit refresh can be
    // boosted above SDR white (BFI needs the headroom; in SDR the boost is
    // clipped and Variable MPRT spills it all into the dark refresh).
    bool upgrade = false;
    // Not in DXVK games: an HDR10 swap chain makes the NVIDIA driver present
    // through DXGI / D3D11, which in that process are DXVK's own DLLs -- the
    // presenter's first present never returned (Twelve Minutes).
    static const bool dxvk = DxvkInProcess();
    if (dxvk && s.sdrToHdr == 1 && ci->imageColorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
    {
        static bool logged = false;
        if (!logged) { logged = true; LOGI("BFI Presenter: DXVK game -- SDR stays SDR (SdrToHdr=2 forces HDR10; needs NVIDIA 'Vulkan/OpenGL present method: Prefer native')"); }
    }
    const VkFormat gf = ci->imageFormat;
    const bool sdrFmt = gf == VK_FORMAT_B8G8R8A8_UNORM || gf == VK_FORMAT_R8G8B8A8_UNORM || gf == VK_FORMAT_B8G8R8A8_SRGB ||
                        gf == VK_FORMAT_R8G8B8A8_SRGB || gf == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || gf == VK_FORMAT_A2R10G10B10_UNORM_PACK32;
    if ((!dxvk || s.sdrToHdr == 2) && s.sdrToHdr && ci->imageColorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR && sdrFmt && g_colorspaceExt.load() &&
        inst->GetPhysicalDeviceSurfaceFormatsKHR)
    {
        uint32_t nf = 0;
        inst->GetPhysicalDeviceSurfaceFormatsKHR(d->phys, ci->surface, &nf, nullptr);
        std::vector<VkSurfaceFormatKHR> sf(nf);
        if (nf) inst->GetPhysicalDeviceSurfaceFormatsKHR(d->phys, ci->surface, &nf, sf.data());
        for (const VkFormat want : { VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_FORMAT_A2R10G10B10_UNORM_PACK32 })
            for (const auto &f : sf)
                if (!upgrade && f.format == want && f.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT)
                {
                    upgrade = true;
                    rci.imageFormat = want;
                    rci.imageColorSpace = VK_COLOR_SPACE_HDR10_ST2084_EXT;
                    rci.flags &= ~VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR;
                }
        if (!upgrade) LOGI("BFI Presenter: SDR game; the display offers no HDR10 output (Windows HDR off?) -- staying SDR, use Gain 0.5");
    }
    if (!upgrade && getenv("BFI_PRESENTER_FAKEHDR")) upgrade = true;   // test builds: PQ into the SDR swap chain
    ChainCopy chainCopy;
    FilterSwapchainChain(ci->pNext, chainCopy, upgrade, d->fse);
    rci.pNext = chainCopy.head;
    // Exclusive fullscreen for the presenter's own swap chain: Windows then
    // flips its images straight to the display and overlays (ReShade's,
    // RivaTuner's) draw into them instead of moving presentation into the
    // compositor -- which broke the strobe's timing for good once an overlay
    // had been open (Indiana Jones).
    VkSurfaceFullScreenExclusiveWin32InfoEXT fseWin = { VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_WIN32_INFO_EXT };
    VkSurfaceFullScreenExclusiveInfoEXT fseInfo = { VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT };
    bool fseChain = false;
    if (d->fse)
    {
        // The game's own choice (Indiana Jones sets one) is replaced on the
        // presenter's swap chain: the game never presents to it.
        int gameMode = -1;
        for (const VkBaseInStructure *b = (const VkBaseInStructure *)ci->pNext; b; b = b->pNext)
            if (b->sType == VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT)
                gameMode = (int)((const VkSurfaceFullScreenExclusiveInfoEXT *)b)->fullScreenExclusive;
        if (gameMode >= 0) LOGI("BFI Presenter: the game asks for full-screen exclusive mode %d -- the presenter's swap chain uses application-controlled", gameMode);
        HWND wnd = nullptr;
        {
            std::lock_guard<std::mutex> l(g_mapLock);
            auto it = g_surfaceWindow.find((uint64_t)ci->surface);
            if (it != g_surfaceWindow.end()) wnd = (HWND)it->second;
        }
        if (wnd)
        {
            fseWin.hmonitor = MonitorFromWindow(wnd, MONITOR_DEFAULTTONEAREST);
            fseInfo.fullScreenExclusive = VK_FULL_SCREEN_EXCLUSIVE_APPLICATION_CONTROLLED_EXT;
            fseInfo.pNext = &fseWin;
            fseWin.pNext = rci.pNext;
            rci.pNext = &fseInfo;
            fseChain = true;
        }
        else LOGI("BFI Presenter: exclusive fullscreen not requested (window unknown)");
    }
    VkSwapchainKHR real = VK_NULL_HANDLE;
    VkResult r = d->CreateSwapchainKHR(device, &rci, alloc, &real);
    if (r != VK_SUCCESS && fseChain)
    {
        LOGW("BFI Presenter: swap chain with exclusive fullscreen refused (%d) -- without it", (int)r);
        rci.pNext = fseWin.pNext;
        fseChain = false;
        r = d->CreateSwapchainKHR(device, &rci, alloc, &real);
    }
    if (r != VK_SUCCESS && upgrade)
    {
        LOGW("BFI Presenter: HDR10 swap chain refused (%d) -- staying SDR", (int)r);
        upgrade = false;
        rci.imageFormat = ci->imageFormat;
        rci.imageColorSpace = ci->imageColorSpace;
        rci.flags = ci->flags;
        ChainCopy c2;
        FilterSwapchainChain(ci->pNext, c2, false, d->fse);
        rci.pNext = c2.head;
        r = d->CreateSwapchainKHR(device, &rci, alloc, &real);
    }
    if (r == VK_ERROR_NATIVE_WINDOW_IN_USE_KHR)
    {
        // An earlier swap chain of ours still holds the window (the game made
        // a new one without passing the old as oldSwapchain): retire it.
        Swapchain *prev = nullptr;
        {
            std::lock_guard<std::mutex> l(g_mapLock);
            for (auto &kv : g_swapchains)
                if (kv.second->surface == ci->surface && kv.second != old && kv.second->d == d) { prev = kv.second; break; }
        }
        if (prev)
        {
            prev->retired.store(true);
            StopPresenter(prev);
            rci.oldSwapchain = prev->real;
            r = d->CreateSwapchainKHR(device, &rci, alloc, &real);
            LOGI("BFI Presenter: the window was still held by the previous swap chain -- retired it (%d)", (int)r);
        }
    }
    if (r != VK_SUCCESS)
    {
        LOGE("BFI Presenter: creating the real swap chain failed (%d) -- not managed", (int)r);
        SetReason(0, "Not managed: the real swap chain could not be created (%d).", (int)r);
        return d->CreateSwapchainKHR(device, ci, alloc, out);
    }
    Swapchain *sc = new Swapchain();
    sc->d = d;
    sc->real = real;
    sc->surface = ci->surface;
    sc->fse = fseChain;
    if (fseChain)
    {
        const VkResult fr = d->AcquireFullScreenExclusiveModeEXT(device, real);
        sc->fseHeld = fr == VK_SUCCESS;
        LOGI("BFI Presenter: exclusive fullscreen %s (%d)", sc->fseHeld ? "acquired" : "not acquired yet -- retried while presenting", (int)fr);
    }
    {
        std::lock_guard<std::mutex> l(g_mapLock);
        auto it = g_surfaceWindow.find((uint64_t)ci->surface);
        sc->hwnd = it == g_surfaceWindow.end() ? nullptr : it->second;
    }
    sc->format = ci->imageFormat;
    sc->colorSpace = ci->imageColorSpace;
    sc->extent = ci->imageExtent;
    sc->realUsage = rci.imageUsage;
    sc->realFormat = rci.imageFormat;
    sc->hdrUpgrade = upgrade;
    sc->rtPresent = rtPresent;
    if (upgrade) LOGI("BFI Presenter: SDR game presented as HDR10 (SDR white %.0f nits) for BFI headroom", s.sdrWhite);
    sc->maxAhead.store(s.autoAhead && s.maxAhead ? 1 : s.maxAhead);
    if (!BuildSC(sc, ci))
    {
        d->DestroySwapchainKHR(device, real, alloc);
        delete sc;
        SetReason(0, "Not managed: the stand-in images could not be created.");
        return d->CreateSwapchainKHR(device, ci, alloc, out);
    }
    {
        std::lock_guard<std::mutex> l(g_mapLock);
        g_swapchains[(uint64_t)real] = sc;
    }
    *out = real;
    LOGI("BFI Presenter: managing swap chain %ux%u format %d colour space %d: %u stand-in images for the game, %u real "
         "(game asked for %u, present mode %d)", ci->imageExtent.width, ci->imageExtent.height, (int)ci->imageFormat,
         (int)ci->imageColorSpace, sc->nVirt, sc->nReal, ci->minImageCount, (int)ci->presentMode);
    {
        std::lock_guard<std::mutex> l(g_cfgLock);
        g_status.width = ci->imageExtent.width;
        g_status.height = ci->imageExtent.height;
        g_status.images = sc->nVirt;
        g_status.realImages = sc->nReal;
        g_status.format = (int)ci->imageFormat;
        g_status.colorSpace = (int)ci->imageColorSpace;
        g_status.sharedQueue = d->sharedQueue ? 1 : 0;
    }
    SetReason(1, "Managing the swap chain (%ux%u, %u images).", ci->imageExtent.width, ci->imageExtent.height, sc->nVirt);
    return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL Bfi_DestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks *alloc)
{
    DeviceData *d = GetDev(Key(device));
    if (!d) return;
    Swapchain *sc = nullptr;
    {
        std::lock_guard<std::mutex> l(g_mapLock);
        auto it = g_swapchains.find((uint64_t)swapchain);
        if (it != g_swapchains.end()) { sc = it->second; g_swapchains.erase(it); }
    }
    if (sc)
    {
        DestroySCResources(sc);
        LOGI("BFI Presenter: swap chain destroyed");
        delete sc;
        // Games recreate a swap chain by creating the new one first and then
        // destroying the old one: only go back to "waiting" when no managed
        // swap chain is left (it overwrote the new one's status).
        bool any;
        {
            std::lock_guard<std::mutex> l(g_mapLock);
            any = !g_swapchains.empty();
        }
        if (!any) SetReason(0, "Waiting for the game's swap chain.");
    }
    d->DestroySwapchainKHR(device, swapchain, alloc);
}

static VKAPI_ATTR VkResult VKAPI_CALL Bfi_GetSwapchainImagesKHR(VkDevice device, VkSwapchainKHR swapchain, uint32_t *count, VkImage *images)
{
    DeviceData *d = GetDev(Key(device));
    Swapchain *sc = GetSC(swapchain);
    if (!sc) return d->GetSwapchainImagesKHR(device, swapchain, count, images);
    if (!images) { *count = sc->nVirt; return VK_SUCCESS; }
    const uint32_t n = std::min(*count, sc->nVirt);
    for (uint32_t i = 0; i < n; i++) images[i] = sc->virt[i];
    *count = n;
    return n < sc->nVirt ? VK_INCOMPLETE : VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL Bfi_AcquireNextImageKHR(VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout,
                                                              VkSemaphore sem, VkFence fence, uint32_t *idx)
{
    Swapchain *sc = GetSC(swapchain);
    if (!sc) return GetDev(Key(device))->AcquireNextImageKHR(device, swapchain, timeout, sem, fence, idx);
    return AcquireVirtual(sc, sem, fence, idx);
}
static VKAPI_ATTR VkResult VKAPI_CALL Bfi_AcquireNextImage2KHR(VkDevice device, const VkAcquireNextImageInfoKHR *info, uint32_t *idx)
{
    Swapchain *sc = GetSC(info->swapchain);
    if (!sc) return GetDev(Key(device))->AcquireNextImage2KHR(device, info, idx);
    return AcquireVirtual(sc, info->semaphore, info->fence, idx);
}
static VKAPI_ATTR VkResult VKAPI_CALL Bfi_GetSwapchainStatusKHR(VkDevice device, VkSwapchainKHR swapchain)
{
    Swapchain *sc = GetSC(swapchain);
    if (!sc) return GetDev(Key(device))->GetSwapchainStatusKHR(device, swapchain);
    if (sc->retired.load()) return VK_ERROR_OUT_OF_DATE_KHR;
    const int st = sc->status.load();
    if (st != VK_SUCCESS) return (VkResult)st;
    return sc->suboptimal.load() ? VK_SUBOPTIMAL_KHR : VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL Bfi_ReleaseSwapchainImagesEXT(VkDevice device, const VkReleaseSwapchainImagesInfoEXT *info)
{
    Swapchain *sc = GetSC(info->swapchain);
    if (!sc) return GetDev(Key(device))->ReleaseSwapchainImagesEXT(device, info);
    return VK_SUCCESS;                                     // stand-in images need no release
}
// VK_KHR_present_wait (DXVK uses it for pacing): a game present counts as
// done once its frame (or a later one) has been shown.
static VKAPI_ATTR VkResult VKAPI_CALL Bfi_WaitForPresentKHR(VkDevice device, VkSwapchainKHR swapchain, uint64_t presentId, uint64_t timeout)
{
    Swapchain *sc = GetSC(swapchain);
    if (!sc) return GetDev(Key(device))->WaitForPresentKHR(device, swapchain, presentId, timeout);
    const double until = Now() + (timeout == UINT64_MAX ? 1e9 : (double)timeout * 1e-9);
    std::unique_lock<std::mutex> l(sc->presIdLock);
    while (sc->shownPresentId.load() < presentId)
    {
        if (sc->retired.load() || sc->status.load() != VK_SUCCESS) return VK_ERROR_OUT_OF_DATE_KHR;
        if (!sc->running.load() && sc->failed.load()) return VK_SUCCESS;
        const double left = until - Now();
        if (left <= 0.0) return VK_TIMEOUT;
        sc->presIdCv.wait_for(l, std::chrono::duration<double>(std::min(left, 0.05)));
    }
    return VK_SUCCESS;
}

// ---------------------------------------------------------------- present
static std::atomic<bool> g_callerChecked{false};
static void CheckCaller(void *ret)
{
    if (g_callerChecked.exchange(true)) return;
    char mod[64] = "?";
    bool reshadeLoaded = false;
#ifdef _WIN32
    HMODULE h = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)ret, &h) && h)
    {
        char p[MAX_PATH];
        GetModuleFileNameA(h, p, MAX_PATH);
        const char *b = strrchr(p, '\\');
        snprintf(mod, sizeof(mod), "%s", b ? b + 1 : p);
    }
    reshadeLoaded = GetModuleHandleA("ReShade64.dll") != nullptr || GetModuleHandleA("ReShade32.dll") != nullptr;
    // ReShade anywhere above us on the call stack is what matters (other
    // layers, e.g. Steam's overlay, may sit between ReShade and this layer).
    bool onStack = false;
    {
        void *frames[48];
        const USHORT nfr = RtlCaptureStackBackTrace(0, 48, frames, nullptr);
        for (USHORT k = 0; k < nfr && !onStack; k++)
        {
            HMODULE fm = nullptr;
            char fp[MAX_PATH];
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)frames[k], &fm) &&
                fm && GetModuleFileNameA(fm, fp, MAX_PATH))
            {
                for (char *c = fp; *c; c++) *c = (char)tolower((unsigned char)*c);
                const char *bn = strrchr(fp, '\\');
                if (strstr(bn ? bn : fp, "reshade")) onStack = true;
            }
        }
    }
#else
    Dl_info di;
    if (dladdr(ret, &di) && di.dli_fname)
    {
        const char *b = strrchr(di.dli_fname, '/');
        snprintf(mod, sizeof(mod), "%s", b ? b + 1 : di.dli_fname);
    }
#endif
    std::string lm = mod;
    for (char &c : lm) c = (char)tolower((unsigned char)c);
    bool fromReshade = lm.find("reshade") != std::string::npos;
#ifdef _WIN32
    if (onStack) fromReshade = true;
#endif
    int order = fromReshade ? 1 : (reshadeLoaded ? 2 : 0);
    if (fromReshade) LOGI("BFI Presenter: presents arrive from %s with ReShade above -- the layer is below ReShade (correct)", mod);
    else if (reshadeLoaded)
        LOGE("BFI Presenter: presents arrive from %s, not from ReShade -- the layer is ABOVE ReShade, so ReShade's effects "
             "would run on every strobed refresh. Re-run install_vulkan_layer.bat (it must be registered after ReShade).", mod);
    else LOGI("BFI Presenter: presents arrive from %s (ReShade is not loaded)", mod);
    std::lock_guard<std::mutex> l(g_cfgLock);
    g_status.layerOrder = order;
    snprintf(g_status.caller, sizeof(g_status.caller), "%s", mod);
}

#if defined(_MSC_VER)
#include <intrin.h>
#define BFI_RETADDR() _ReturnAddress()
#else
#define BFI_RETADDR() __builtin_return_address(0)
#endif

#include "bfi_hudprobe_vk.h"   // HUD probe (1.0.60 test): "Log how the game draws its HUD"
#include "bfi_hudcap_vk.h"     // HUD capture (1.0.60 test): the frame before and after the game's HUD
static double FpsCapWait(float fps, Swapchain *g)
{
    thread_local double nextT = 0.0, phase = -1.0;
    const double iv = 1.0 / std::max(20.0f, fps);
    const double now = Now();
    if (nextT <= 0.0 || now > nextT + iv || nextT - now > 2.0 * iv) nextT = now;   // start, a hitch, or a changed rate
    const int sh = g_fpsCapShiftUs.exchange(0);
    int steps = 0;
    if (g)
    {
        uint64_t c = 0; int sl = 0; double tick = 0.0;
        for (int i = 0; i < 4; i++)
        {
            c = g->ticks.load(); sl = g->tickSlot.load(); tick = g->tickT.load();
            if (g->ticks.load() == c) break;
        }
        const double per = g->period.load();
        const double cyc = per * std::max(1, g->strobeFrames.load());
        const double k = cyc > 0.0 ? iv / cyc : 0.0;
        for (int m = 1; m <= 4 && k >= 0.9; m++)
            if (fabs(k * m - std::floor(k * m + 0.5)) * cyc < 0.0003) { steps = m; break; }
        if (steps && tick > 0.0 && per > 0.0 && now - tick < 0.1)
        {
            const double step = cyc / steps, cycStart = tick - sl * per;
            if (phase < 0.0 || g_fpsCapGrid.load() != steps) phase = std::fmod(nextT - cycStart, step);   // keeps where it began
            phase += sh * 1e-6;
            double ph = std::fmod(phase, step);
            if (ph < 0.0) ph += step;
            phase = ph;
            // t8: only a release still ahead is placed on the grid, and never more than a quarter step later: a game
            // running late (Uncharted at 45 fps near its limit) had each late frame rounded up to the next grid point
            // and held 43 fps with 22 % uneven steps.
            if (nextT > now)
            {
                const double g = cycStart + ph + std::floor((nextT - cycStart - ph) / step + 0.5) * step;
                if (g - nextT <= 0.25 * step || g < nextT) nextT = std::max(now, g);
            }
        }
        else steps = 0;
    }
    if (!steps) phase = -1.0;
    g_fpsCapGrid.store(steps);
    const double t0 = Now();
    while (nextT - Now() > 0.015) SleepSec(0.010);
    SleepUntil(nextT);
    nextT += iv;
    return Now() - t0;
}

static VKAPI_ATTR VkResult VKAPI_CALL Bfi_QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR *pi)
{
    DeviceData *d = GetDev(Key(queue));
    if (!d) return VK_ERROR_DEVICE_LOST;
    std::vector<uint32_t> ours, others;
    if (g_active)
        for (uint32_t i = 0; i < pi->swapchainCount; i++)
            (GetSC(pi->pSwapchains[i]) ? ours : others).push_back(i);
    if (ours.empty())
    {
        std::unique_lock<std::recursive_mutex> ql(d->qlock, std::defer_lock);
        if (IsOurQueue(d, queue)) ql.lock();
        return d->QueuePresentKHR(queue, pi);
    }
    // No queue lock held here: GameFrame locks around its own submit only (it
    // may wait for the presenter in the frame cap).
    CheckCaller(BFI_RETADDR());
    if (vhp::Running())                                  // 1.0.60: the HUD probe -- the game's images this frame
        if (Swapchain *psc = GetSC(pi->pSwapchains[ours[0]])) vhp::AtPresent(psc->virt, psc->nVirt, psc->extent);

    const uint64_t *ids = nullptr;
    const VkFence *presentFences = nullptr;     // swapchain maintenance1 (DXVK 3)
    for (const VkBaseInStructure *p = (const VkBaseInStructure *)pi->pNext; p; p = p->pNext)
        if (p->sType == VK_STRUCTURE_TYPE_PRESENT_ID_KHR)
        {
            const VkPresentIdKHR *pid = (const VkPresentIdKHR *)p;
            if (pid->swapchainCount == pi->swapchainCount) ids = pid->pPresentIds;
        }
        else if ((int)p->sType == 1000275001)   // VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_KHR / _EXT
        {
            const VkSwapchainPresentFenceInfoEXT *pf = (const VkSwapchainPresentFenceInfoEXT *)p;
            if (pf->swapchainCount == pi->swapchainCount) presentFences = pf->pFences;
        }

    // Other swap chains in the same call wait on our copy instead of the
    // game's semaphores (which the copy consumes).
    static thread_local VkSemaphore chain = VK_NULL_HANDLE;
    if (!others.empty() && !chain)
    {
        VkSemaphoreCreateInfo sci = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        d->CreateSemaphore(d->device, &sci, nullptr, &chain);
    }
    VkResult worst = VK_SUCCESS;
    auto merge = [&](VkResult r) {
        if (r < 0 && worst >= 0) worst = r;
        else if (r == VK_SUBOPTIMAL_KHR && worst == VK_SUCCESS) worst = r;
    };
    bool first = true;
    for (uint32_t i : ours)
    {
        Swapchain *sc = GetSC(pi->pSwapchains[i]);
        const VkResult r = GameFrame(sc, queue, first ? pi->waitSemaphoreCount : 0, first ? pi->pWaitSemaphores : nullptr,
                                     pi->pImageIndices[i], ids ? ids[i] : 0, (first && !others.empty()) ? chain : VK_NULL_HANDLE);
        if (pi->pResults) pi->pResults[i] = r;
        merge(r);
        first = false;
        // Present fence: the game waits on it before it reuses the semaphores
        // and image of this present (DXVK 3 does). Those were consumed by the
        // copy just submitted, so an empty submit behind it signals the fence
        // at the right time. Never signalled, DXVK waited for good (Twelve
        // Minutes froze right after BFI started).
        if (presentFences && presentFences[i])
        {
            std::unique_lock<std::recursive_mutex> ql(d->qlock, std::defer_lock);
            if (IsOurQueue(d, queue)) ql.lock();
            const VkResult fr = d->QueueSubmit(queue, 0, nullptr, presentFences[i]);
            if (fr != VK_SUCCESS) LOGW("BFI Presenter: present fence submit failed (%d)", (int)fr);
            static bool logged = false;
            if (!logged) { logged = true; LOGI("BFI Presenter: the game uses present fences (swapchain maintenance1) -- signalled after each frame's copy"); }
        }
    }
    if (!others.empty())
    {
        std::vector<VkSwapchainKHR> scs;
        std::vector<uint32_t> idx;
        std::vector<VkResult> res(others.size(), VK_SUCCESS);
        for (uint32_t i : others) { scs.push_back(pi->pSwapchains[i]); idx.push_back(pi->pImageIndices[i]); }
        VkPresentInfoKHR p2 = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
        p2.waitSemaphoreCount = 1;
        p2.pWaitSemaphores = &chain;
        p2.swapchainCount = (uint32_t)scs.size();
        p2.pSwapchains = scs.data();
        p2.pImageIndices = idx.data();
        p2.pResults = res.data();
        std::vector<VkFence> otherFences;
        VkSwapchainPresentFenceInfoEXT pf2 = { (VkStructureType)1000275001 };
        if (presentFences)
        {
            for (uint32_t i : others) otherFences.push_back(presentFences[i]);
            pf2.swapchainCount = (uint32_t)otherFences.size();
            pf2.pFences = otherFences.data();
            p2.pNext = &pf2;
        }
        {
            std::unique_lock<std::recursive_mutex> ql(d->qlock, std::defer_lock);
            if (IsOurQueue(d, queue)) ql.lock();
            merge(d->QueuePresentKHR(queue, &p2));
        }
        for (size_t k = 0; k < others.size(); k++)
        {
            if (pi->pResults) pi->pResults[others[k]] = res[k];
            merge(res[k]);
        }
    }
    // The game's thread goes on to its next frame now: release -> flash is measured from here (timing log). The
    // threads that present are logged once each (emulators present from a GPU thread of their own).
    for (uint32_t i : ours)
    {
        Swapchain *sc = GetSC(pi->pSwapchains[i]);
        if (!sc) continue;
        const uint64_t next = sc->frameId + 1;
        sc->gRelT[next % kLr] = Now();
        sc->gRelId[next % kLr] = next;
    }
    {
        static DWORD seen[4] = {};
        const DWORD tid = GetCurrentThreadId();
        for (DWORD &t : seen)
        {
            if (t == tid) break;
            if (t == 0) { t = tid; LOGI("BFI Presenter: game frames presented from thread %lu", (unsigned long)tid); break; }
        }
    }
    return worst;
}

// Queue calls are locked only when the presenter shares the game's queue.
static VKAPI_ATTR VkResult VKAPI_CALL Bfi_QueueSubmit(VkQueue q, uint32_t n, const VkSubmitInfo *s, VkFence f)
{
    DeviceData *d = GetDev(Key(q));
    std::unique_lock<std::recursive_mutex> l(d->qlock, std::defer_lock);
    if (IsOurQueue(d, q)) l.lock();
    vhp::Submit(n, s);
    return d->QueueSubmit(q, n, s, f);
}
static VKAPI_ATTR VkResult VKAPI_CALL Bfi_QueueSubmit2(VkQueue q, uint32_t n, const VkSubmitInfo2 *s, VkFence f)
{
    DeviceData *d = GetDev(Key(q));
    std::unique_lock<std::recursive_mutex> l(d->qlock, std::defer_lock);
    if (IsOurQueue(d, q)) l.lock();
    vhp::Submit2(n, s);
    return d->QueueSubmit2(q, n, s, f);
}
static VKAPI_ATTR VkResult VKAPI_CALL Bfi_QueueSubmit2KHR(VkQueue q, uint32_t n, const VkSubmitInfo2 *s, VkFence f)
{
    DeviceData *d = GetDev(Key(q));
    std::unique_lock<std::recursive_mutex> l(d->qlock, std::defer_lock);
    if (IsOurQueue(d, q)) l.lock();
    vhp::Submit2(n, s);
    return d->QueueSubmit2KHR(q, n, s, f);
}
static VKAPI_ATTR VkResult VKAPI_CALL Bfi_QueueBindSparse(VkQueue q, uint32_t n, const VkBindSparseInfo *s, VkFence f)
{
    DeviceData *d = GetDev(Key(q));
    std::unique_lock<std::recursive_mutex> l(d->qlock, std::defer_lock);
    if (IsOurQueue(d, q)) l.lock();
    return d->QueueBindSparse(q, n, s, f);
}
static VKAPI_ATTR VkResult VKAPI_CALL Bfi_QueueWaitIdle(VkQueue q)
{
    DeviceData *d = GetDev(Key(q));
    std::unique_lock<std::recursive_mutex> l(d->qlock, std::defer_lock);
    if (IsOurQueue(d, q)) l.lock();
    return d->QueueWaitIdle(q);
}
// vkDeviceWaitIdle needs every queue externally synchronised -- ours included.
static VKAPI_ATTR VkResult VKAPI_CALL Bfi_DeviceWaitIdle(VkDevice device)
{
    DeviceData *d = GetDev(Key(device));
    std::lock_guard<std::recursive_mutex> l(d->qlock);
    return d->DeviceWaitIdle(device);
}
static VKAPI_ATTR void VKAPI_CALL Bfi_GetDeviceQueue(VkDevice device, uint32_t family, uint32_t index, VkQueue *q)
{
    DeviceData *d = GetDev(Key(device));
    d->GetDeviceQueue(device, family, index, q);
    if (*q)
    {
        std::lock_guard<std::mutex> l(g_mapLock);
        g_queueFamily[(void *)*q] = family;
    }
}
static VKAPI_ATTR void VKAPI_CALL Bfi_GetDeviceQueue2(VkDevice device, const VkDeviceQueueInfo2 *info, VkQueue *q);
static VKAPI_ATTR void VKAPI_CALL Bfi_GetDeviceQueue2(VkDevice device, const VkDeviceQueueInfo2 *info, VkQueue *q)
{
    DeviceData *d = GetDev(Key(device));
    d->GetDeviceQueue2(device, info, q);
    if (*q)
    {
        std::lock_guard<std::mutex> l(g_mapLock);
        g_queueFamily[(void *)*q] = info->queueFamilyIndex;
    }
}

// ---------------------------------------------------------------- ReShade settings window (Windows)
#ifdef _WIN32
static HMODULE g_module = nullptr;
static void TryRegisterReShade();
static void UnregisterReShade();
#else
static void TryRegisterReShade() {}
static void UnregisterReShade() {}
#endif

// ---------------------------------------------------------------- activation
static std::once_flag g_initOnce;
static void InitProcess()
{
    std::call_once(g_initOnce, [] {
        FindExe();
        const char *iniEnv = getenv("BFI_PRESENTER_INI");
        g_iniPath = iniEnv && *iniEnv ? iniEnv : g_exeDir + "BFIPresenter.ini";
        {
            const size_t k = g_iniPath.find_last_of("\\/");
            g_outDir = k == std::string::npos ? g_exeDir : g_iniPath.substr(0, k + 1);
        }
        FILE *f = fopen(g_iniPath.c_str(), "r");
        const bool haveIni = f != nullptr;
        if (f) fclose(f);
        const char *force = getenv("BFI_PRESENTER_VK");
        bool enabled = haveIni && KvInt(ReadIni(), "VulkanLayer", 1) != 0;
        if (force && *force) enabled = atoi(force) != 0;
        g_active = enabled;
        if (!g_active) return;                       // no ini: stay silent (no log file)
        if (const char *dmp = getenv("BFI_PRESENTER_DUMP")) g_dumpFrames = atoi(dmp);
        LoadShared();
        LOGI("BFI Presenter: active in %s (settings: %s%s)", g_exeName.c_str(), g_iniPath.c_str(), haveIni ? "" : ", not found -- defaults");
    });
}

// ---------------------------------------------------------------- instance / device
static VKAPI_ATTR VkResult VKAPI_CALL Bfi_CreateInstance(const VkInstanceCreateInfo *ci, const VkAllocationCallbacks *a, VkInstance *out)
{
    InitProcess();
    VkLayerInstanceCreateInfo *chain = (VkLayerInstanceCreateInfo *)ci->pNext;
    while (chain && !(chain->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO && chain->function == VK_LAYER_LINK_INFO))
        chain = (VkLayerInstanceCreateInfo *)chain->pNext;
    if (!chain || !chain->u.pLayerInfo) return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkGetInstanceProcAddr gipa = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;
    PFN_vkCreateInstance create = (PFN_vkCreateInstance)gipa(VK_NULL_HANDLE, "vkCreateInstance");
    if (!create) return VK_ERROR_INITIALIZATION_FAILED;
    // HDR10 presentation of SDR games needs VK_EXT_swapchain_colorspace; add
    // it when the game didn't (and drop it again if the driver refuses).
    std::vector<const char *> exts(ci->ppEnabledExtensionNames, ci->ppEnabledExtensionNames + ci->enabledExtensionCount);
    bool hasCs = false, hasSc2 = false;
    for (const char *e : exts)
    {
        if (!strcmp(e, "VK_EXT_swapchain_colorspace")) hasCs = true;
        if (!strcmp(e, "VK_KHR_get_surface_capabilities2")) hasSc2 = true;
    }
    VkResult r = VK_ERROR_EXTENSION_NOT_PRESENT;
    bool wantSc2 = false;
    if (g_active && !hasSc2)
    {
        std::lock_guard<std::mutex> l(g_cfgLock);
        wantSc2 = g_shared.vkExclusive != 0;
    }
    if (g_active && (!hasCs || wantSc2))
    {
        VkInstanceCreateInfo mci = *ci;
        std::vector<const char *> e2 = exts;
        if (!hasCs) e2.push_back("VK_EXT_swapchain_colorspace");
        if (wantSc2) e2.push_back("VK_KHR_get_surface_capabilities2");
        mci.enabledExtensionCount = (uint32_t)e2.size();
        mci.ppEnabledExtensionNames = e2.data();
        r = create(&mci, a, out);
        if (r == VK_SUCCESS) { hasCs = true; if (wantSc2) hasSc2 = true; }
        else if (wantSc2 && !hasCs)
        {
            e2 = exts; e2.push_back("VK_EXT_swapchain_colorspace");
            mci.enabledExtensionCount = (uint32_t)e2.size();
            mci.ppEnabledExtensionNames = e2.data();
            r = create(&mci, a, out);
            if (r == VK_SUCCESS) hasCs = true;
        }
    }
    if (r != VK_SUCCESS) r = create(ci, a, out);
    if (r != VK_SUCCESS) return r;
    if (g_active) { g_colorspaceExt.store(hasCs); g_surfCaps2Ext.store(hasSc2); }
    InstanceData *id = new InstanceData();
    id->instance = *out;
    id->gipa = gipa;
#define X(n) id->n = (PFN_vk##n)gipa(*out, "vk" #n);
    BFI_INSTANCE_FUNCS(X)
#undef X
#ifdef _WIN32
    id->CreateWin32SurfaceKHR = (PFN_vkCreateWin32SurfaceKHR)gipa(*out, "vkCreateWin32SurfaceKHR");
#endif
    std::lock_guard<std::mutex> l(g_mapLock);
    g_instances[Key(*out)] = id;
    return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL Bfi_DestroyInstance(VkInstance instance, const VkAllocationCallbacks *a)
{
    InstanceData *id = nullptr;
    bool last = false;
    {
        std::lock_guard<std::mutex> l(g_mapLock);
        auto it = g_instances.find(Key(instance));
        if (it == g_instances.end()) return;
        id = it->second;
        g_instances.erase(it);
        last = g_instances.empty();
    }
    if (last && g_active) UnregisterReShade();
    id->DestroyInstance(instance, a);
    delete id;
}

#ifdef _WIN32
static VKAPI_ATTR VkResult VKAPI_CALL Bfi_CreateWin32SurfaceKHR(VkInstance instance, const VkWin32SurfaceCreateInfoKHR *ci,
                                                                const VkAllocationCallbacks *a, VkSurfaceKHR *out)
{
    InstanceData *id = GetInst(Key(instance));
    VkResult r = id->CreateWin32SurfaceKHR(instance, ci, a, out);
    if (r == VK_SUCCESS)
    {
        std::lock_guard<std::mutex> l(g_mapLock);
        g_surfaceWindow[(uint64_t)*out] = (void *)ci->hwnd;
    }
    return r;
}
#endif

static VKAPI_ATTR VkResult VKAPI_CALL Bfi_CreateDevice(VkPhysicalDevice phys, const VkDeviceCreateInfo *ci,
                                                       const VkAllocationCallbacks *a, VkDevice *out)
{
    InstanceData *id = GetInst(Key(phys));
    VkLayerDeviceCreateInfo *chain = (VkLayerDeviceCreateInfo *)ci->pNext, *cb = nullptr;
    for (VkLayerDeviceCreateInfo *p = chain; p; p = (VkLayerDeviceCreateInfo *)p->pNext)
        if (p->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && p->function == VK_LOADER_DATA_CALLBACK && !cb) cb = p;
    while (chain && !(chain->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && chain->function == VK_LAYER_LINK_INFO))
        chain = (VkLayerDeviceCreateInfo *)chain->pNext;
    if (!id || !chain || !chain->u.pLayerInfo) return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkGetInstanceProcAddr gipa = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    PFN_vkGetDeviceProcAddr gdpa = chain->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;
    PFN_vkCreateDevice create = (PFN_vkCreateDevice)gipa(id->instance, "vkCreateDevice");
    if (!create) return VK_ERROR_INITIALIZATION_FAILED;

    // Presenter queue: one more queue in the game's graphics family, so the
    // presenter never has to share (or lock) the game's queues.
    VkDeviceCreateInfo mci = *ci;
    std::vector<VkDeviceQueueCreateInfo> qci(ci->pQueueCreateInfos, ci->pQueueCreateInfos + ci->queueCreateInfoCount);
    std::vector<float> prio;
    uint32_t family = UINT32_MAX, index = 0;
    bool shared = false;
    bool fseSupported = false, fseOn = false;
    std::vector<const char *> dexts(ci->ppEnabledExtensionNames, ci->ppEnabledExtensionNames + ci->enabledExtensionCount);
    // Realtime queue (see DeviceData::rtFamily)
    uint32_t rtFamily = UINT32_MAX;
    float rtQPrio = 1.0f;
    // 1.0.58: where the game uses the compute family itself, the presenter still takes a queue of its own there, at the
    // ordinary priority (raising it would raise the game's compute work too): the compute path -- and with it the CRT
    // hand-off -- works there as well (Indiana Jones and the Great Circle)
    uint32_t rtIndex = 0;
    int rtInGame = -1;                                   // the game's queue create info the presenter's queue was added to
    std::vector<float> prioC;
    VkDeviceQueueGlobalPriorityCreateInfoKHR gpci = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO_KHR };
    const char *gpAdded = nullptr;
    bool gpK = false, gpE = false;
    if (g_active)
    {
        uint32_t nf = 0;
        id->GetPhysicalDeviceQueueFamilyProperties(phys, &nf, nullptr);
        std::vector<VkQueueFamilyProperties> fp(nf);
        id->GetPhysicalDeviceQueueFamilyProperties(phys, &nf, fp.data());
        // Diagnostics for presenter-queue priority work: families and whether
        // the driver offers queue global priority.
        {
            uint32_t ne = 0;
            id->EnumerateDeviceExtensionProperties(phys, nullptr, &ne, nullptr);
            std::vector<VkExtensionProperties> ep(ne);
            if (ne) id->EnumerateDeviceExtensionProperties(phys, nullptr, &ne, ep.data());
            for (auto &e : ep)
            {
                if (!strcmp(e.extensionName, "VK_KHR_global_priority")) gpK = true;
                if (!strcmp(e.extensionName, "VK_EXT_global_priority")) gpE = true;
                if (!strcmp(e.extensionName, "VK_EXT_full_screen_exclusive")) fseSupported = true;
            }
            std::string fams;
            for (uint32_t i = 0; i < nf; i++)
            {
                char b[64];
                snprintf(b, sizeof(b), "%s%u:%s%s%s x%u", i ? ", " : "", i, (fp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) ? "G" : "",
                         (fp[i].queueFlags & VK_QUEUE_COMPUTE_BIT) ? "C" : "", (fp[i].queueFlags & VK_QUEUE_TRANSFER_BIT) ? "T" : "", fp[i].queueCount);
                fams += b;
            }
            LOGI("BFI Presenter: queue families %s; global priority: KHR %s, EXT %s", fams.c_str(), gpK ? "yes" : "no", gpE ? "yes" : "no");
        }
        int which = -1;
        for (size_t i = 0; i < qci.size(); i++)
            if (qci[i].queueFamilyIndex < nf && (fp[qci[i].queueFamilyIndex].queueFlags & VK_QUEUE_GRAPHICS_BIT) &&
                !(qci[i].flags & VK_DEVICE_QUEUE_CREATE_PROTECTED_BIT)) { which = (int)i; break; }
        Settings s;
        {
            std::lock_guard<std::mutex> l(g_cfgLock);
            s = g_shared;
        }
        if (which >= 0)
        {
            family = qci[which].queueFamilyIndex;
            if (s.ownQueue && fp[family].queueCount > qci[which].queueCount)
            {
                prio.assign(qci[which].pQueuePriorities, qci[which].pQueuePriorities + qci[which].queueCount);
                prio.push_back(1.0f);
                index = qci[which].queueCount;
                qci[which].queueCount++;
                qci[which].pQueuePriorities = prio.data();
                mci.pQueueCreateInfos = qci.data();
            }
            else { shared = true; index = 0; }
        }
        if (which >= 0 && !shared && s.queuePriority > 0)
        {
            // A compute-only family the game creates no queues in.
            uint32_t cf = UINT32_MAX, used = UINT32_MAX;
            for (uint32_t i = 0; i < nf && cf == UINT32_MAX; i++)
            {
                if (!(fp[i].queueFlags & VK_QUEUE_COMPUTE_BIT) || (fp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) || !fp[i].queueCount) continue;
                bool gameUses = false;
                for (auto &q : qci) if (q.queueFamilyIndex == i) gameUses = true;
                if (gameUses) { if (used == UINT32_MAX) used = i; continue; }
                cf = i;
            }
            if (!gpK && !gpE)
                LOGI("BFI Presenter: presenter GPU queue priority not raised -- the driver offers no queue global priority");
            else if (cf == UINT32_MAX)
                LOGI("BFI Presenter: presenter GPU queue priority not raised -- %s", used != UINT32_MAX ?
                     "the game uses the compute queue family itself (raising it would raise the game's compute work too)" :
                     "the GPU has no separate compute queue family");
            if ((gpK || gpE) && cf == UINT32_MAX && used != UINT32_MAX)
            {
                for (size_t i = 0; i < qci.size() && rtInGame < 0; i++)
                    if (qci[i].queueFamilyIndex == used && !(qci[i].flags & VK_DEVICE_QUEUE_CREATE_PROTECTED_BIT) &&
                        fp[used].queueCount > qci[i].queueCount)
                    {
                        prioC.assign(qci[i].pQueuePriorities, qci[i].pQueuePriorities + qci[i].queueCount);
                        prioC.push_back(1.0f);
                        rtIndex = qci[i].queueCount;
                        qci[i].queueCount++;
                        qci[i].pQueuePriorities = prioC.data();
                        mci.pQueueCreateInfos = qci.data();
                        rtFamily = used; rtInGame = (int)i;
                        gpci.globalPriority = (VkQueueGlobalPriorityKHR)0;
                    }
            }
            else
            {
                rtFamily = cf;
                gpci.globalPriority = s.queuePriority >= 2 ? VK_QUEUE_GLOBAL_PRIORITY_REALTIME_KHR : VK_QUEUE_GLOBAL_PRIORITY_HIGH_KHR;
                VkDeviceQueueCreateInfo q = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
                q.pNext = &gpci;
                q.queueFamilyIndex = cf;
                q.queueCount = 1;
                q.pQueuePriorities = &rtQPrio;
                qci.push_back(q);
                mci.pQueueCreateInfos = qci.data();
                mci.queueCreateInfoCount = (uint32_t)qci.size();
                const char *want = gpK ? "VK_KHR_global_priority" : "VK_EXT_global_priority";
                bool has = false;
                for (const char *e : dexts) if (!strcmp(e, "VK_KHR_global_priority") || !strcmp(e, "VK_EXT_global_priority")) has = true;
                if (!has) { dexts.push_back(want); gpAdded = want; }
                mci.enabledExtensionCount = (uint32_t)dexts.size();
                mci.ppEnabledExtensionNames = dexts.data();
            }
        }
    }
    if (g_active)
    {
        bool want = false;
        {
            std::lock_guard<std::mutex> l(g_cfgLock);
            want = g_shared.vkExclusive != 0;
        }
        bool has = false;
        for (const char *e : dexts) if (!strcmp(e, "VK_EXT_full_screen_exclusive")) has = true;
        if (want && fseSupported && g_surfCaps2Ext.load())
        {
            if (!has) dexts.push_back("VK_EXT_full_screen_exclusive");
            mci.enabledExtensionCount = (uint32_t)dexts.size();
            mci.ppEnabledExtensionNames = dexts.data();
            fseOn = true;
        }
        else if (want)
            LOGW("BFI Presenter: VulkanExclusiveFullscreen=1 but %s -- not used",
                 !fseSupported ? "the driver has no VK_EXT_full_screen_exclusive" : "VK_KHR_get_surface_capabilities2 could not be enabled");
    }
    VkResult r = create(phys, &mci, a, out);
    if (r != VK_SUCCESS && rtInGame >= 0)
    {
        LOGW("BFI Presenter: a queue of the presenter's own in compute family %u was refused (%d) -- its GPU work stays on the graphics queue", rtFamily, (int)r);
        qci[rtInGame].queueCount--;
        qci[rtInGame].pQueuePriorities = ci->pQueueCreateInfos[rtInGame].pQueuePriorities;
        rtFamily = UINT32_MAX; rtInGame = -1;
        r = create(phys, &mci, a, out);
    }
    while (r != VK_SUCCESS && rtFamily != UINT32_MAX)
    {
        if (gpci.globalPriority == VK_QUEUE_GLOBAL_PRIORITY_REALTIME_KHR)
        {
            LOGW("BFI Presenter: realtime queue priority refused (%d%s) -- trying high", (int)r,
                 r == VK_ERROR_NOT_PERMITTED_KHR ? ": not permitted, see Manager > GPU priority" : "");
            gpci.globalPriority = VK_QUEUE_GLOBAL_PRIORITY_HIGH_KHR;
        }
        else
        {
            LOGW("BFI Presenter: high queue priority refused too (%d) -- the presenter's GPU work stays on the graphics queue", (int)r);
            qci.pop_back();
            mci.queueCreateInfoCount = (uint32_t)qci.size();
            if (gpAdded) dexts.erase(std::find(dexts.begin(), dexts.end(), gpAdded));
            mci.enabledExtensionCount = (uint32_t)dexts.size();
            mci.ppEnabledExtensionNames = dexts.data();
            rtFamily = UINT32_MAX;
        }
        r = create(phys, &mci, a, out);
    }
    if (r != VK_SUCCESS && fseOn)
    {
        LOGW("BFI Presenter: device creation with VK_EXT_full_screen_exclusive failed (%d) -- trying without", (int)r);
        fseOn = false;
        mci.enabledExtensionCount = ci->enabledExtensionCount;
        mci.ppEnabledExtensionNames = ci->ppEnabledExtensionNames;
        r = create(phys, &mci, a, out);
    }
    if (r != VK_SUCCESS && mci.pQueueCreateInfos != ci->pQueueCreateInfos)
    {
        LOGW("BFI Presenter: device creation with an extra queue failed (%d) -- sharing the game's queue", (int)r);
        shared = true; index = 0; fseOn = false;
        r = create(phys, ci, a, out);
    }
    if (r != VK_SUCCESS) return r;

    DeviceData *d = new DeviceData();
    d->device = *out;
    d->phys = phys;
    d->inst = id;
    d->gdpa = gdpa;
    d->setLoaderData = cb ? cb->u.pfnSetDeviceLoaderData : nullptr;
    bool ok = true;
#define X(n) d->n = (PFN_vk##n)gdpa(*out, "vk" #n); if (!d->n) { ok = false; LOGE("BFI Presenter: vk" #n " missing"); }
    BFI_DEVICE_FUNCS(X)
#undef X
#define X(n) d->n = (PFN_vk##n)gdpa(*out, "vk" #n);
    BFI_DEVICE_OPT_FUNCS(X)
#undef X
    d->ok = ok;
    d->fse = fseOn && d->AcquireFullScreenExclusiveModeEXT;
    if (fseOn) LOGI("BFI Presenter: VK_EXT_full_screen_exclusive enabled for the presenter's swap chain%s", d->fse ? "" : " -- but its functions are missing");
    for (uint32_t i = 0; i < ci->queueCreateInfoCount; i++)
        if (std::find(d->families.begin(), d->families.end(), ci->pQueueCreateInfos[i].queueFamilyIndex) == d->families.end())
            d->families.push_back(ci->pQueueCreateInfos[i].queueFamilyIndex);
    id->GetPhysicalDeviceMemoryProperties(phys, &d->mem);
    if (g_active && ok && family != UINT32_MAX)
    {
        d->family = family;
        d->sharedQueue = shared;
        d->GetDeviceQueue(*out, family, index, &d->queue);
        if (d->queue && d->setLoaderData) d->setLoaderData(*out, d->queue);
        VkPhysicalDeviceProperties pp;
        id->GetPhysicalDeviceProperties(phys, &pp);
#ifdef _WIN32
        {
            // The GPU the game renders on, for the system check (its monitor driven by another GPU).
            auto gp2 = (PFN_vkGetPhysicalDeviceProperties2)id->gipa(id->instance, "vkGetPhysicalDeviceProperties2");
            if (!gp2) gp2 = (PFN_vkGetPhysicalDeviceProperties2)id->gipa(id->instance, "vkGetPhysicalDeviceProperties2KHR");
            VkPhysicalDeviceIDProperties idp = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES };
            VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
            p2.pNext = &idp;
            if (gp2) gp2(phys, &p2);
            if (gp2 && idp.deviceLUIDValid)
            {
                LUID l;
                memcpy(&l, idp.deviceLUID, sizeof(l));
                g_sysCheck.SetRenderGpu(l, pp.deviceName);
                g_gpuLoad.SetRenderGpu(l);
            }
        }
#endif
        LOGI("BFI Presenter: device %s -- presenter queue: family %u index %u (%s)", pp.deviceName, family, index,
             shared ? "shared with the game, locked" : "its own");
        if (shared) LOGW("BFI Presenter: no spare queue in family %u -- the presenter shares the game's queue", family);
        if (rtFamily != UINT32_MAX && mci.pQueueCreateInfos != ci->pQueueCreateInfos)
        {
            if (!d->CreateComputePipelines || !d->CmdDispatch)
                LOGW("BFI Presenter: compute entry points missing -- the realtime queue is not used");
            else
            {
                d->GetDeviceQueue(*out, rtFamily, rtIndex, &d->rtQueue);
                if (d->rtQueue && d->setLoaderData) d->setLoaderData(*out, d->rtQueue);
            }
            if (d->rtQueue)
            {
                d->rtFamily = rtFamily;
                d->rtPrio = (int)gpci.globalPriority;
                if (std::find(d->families.begin(), d->families.end(), rtFamily) == d->families.end())
                    d->families.push_back(rtFamily);   // the staging images are read there too
                if (rtInGame >= 0)
                    LOGI("BFI Presenter: presenter GPU queue: compute family %u, a queue of its own (index %u) at the ordinary priority", rtFamily, rtIndex);
                else
                    LOGI("BFI Presenter: presenter GPU queue: compute family %u at global %s priority", rtFamily,
                         d->rtPrio == VK_QUEUE_GLOBAL_PRIORITY_REALTIME_KHR ? "realtime" : "high");
            }
        }
    }
    {
        std::lock_guard<std::mutex> l(g_mapLock);
        g_devices[Key(*out)] = d;
        if (d->queue) g_queueFamily[(void *)d->queue] = family;
    }
    if (g_active) TryRegisterReShade();
    return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL Bfi_DestroyDevice(VkDevice device, const VkAllocationCallbacks *a)
{
    DeviceData *d = nullptr;
    std::vector<Swapchain *> left;
    {
        std::lock_guard<std::mutex> l(g_mapLock);
        auto it = g_devices.find(Key(device));
        if (it == g_devices.end()) return;
        d = it->second;
        g_devices.erase(it);
        for (auto s = g_swapchains.begin(); s != g_swapchains.end();)
            if (s->second->d == d) { left.push_back(s->second); s = g_swapchains.erase(s); }
            else ++s;
    }
    for (Swapchain *sc : left)
    {
        DestroySCResources(sc);
        d->DestroySwapchainKHR(device, sc->real, nullptr);
        delete sc;
    }
    d->DestroyDevice(device, a);
    delete d;
}

static VKAPI_ATTR VkResult VKAPI_CALL Bfi_EnumerateDeviceExtensionProperties(VkPhysicalDevice phys, const char *layer,
                                                                             uint32_t *count, VkExtensionProperties *props)
{
    if (layer && !strcmp(layer, kLayerName)) { *count = 0; return VK_SUCCESS; }
    InstanceData *id = GetInst(Key(phys));
    return id->EnumerateDeviceExtensionProperties(phys, layer, count, props);
}

// ---------------------------------------------------------------- Reflex (VK_NV_low_latency2)
// The game's Reflex calls pass through the layer. Its sleep call (once per rendered frame) tells frame generation
// apart (presents well above it) and is where the automatic frame cap's limit is applied with frame generation; the
// game's own limit is taken out of the driver, which would count the presenter's presents.
static std::atomic<int>  g_vkLlMode{-1}, g_vkLlBoost{-1}, g_vkLlMinUs{-1};
static std::atomic<bool> g_vkSleepSeen{false};
static VKAPI_ATTR VkResult VKAPI_CALL Bfi_SetLatencySleepModeNV(VkDevice device, VkSwapchainKHR sc, const VkLatencySleepModeInfoNV *info)
{
    DeviceData *d = GetDev(Key(device));
    if (!d || !d->SetLatencySleepModeNV) return VK_ERROR_DEVICE_LOST;
    const int mode = info ? (int)info->lowLatencyMode : 0, boost = info ? (int)info->lowLatencyBoost : 0;
    const int us = info ? (int)info->minimumIntervalUs : 0;
    const bool ch1 = g_vkLlMode.exchange(mode) != mode, ch2 = g_vkLlBoost.exchange(boost) != boost;
    g_vkLlMinUs.store(us);
    // Logged when the mode changes or the limit moves by a quarter or more: RPCS3 sets it every frame, a microsecond
    // or two apart each time (2,200 log lines in 80 s).
    static int loggedUs = -1;
    const bool ch3 = loggedUs < 0 || (us == 0) != (loggedUs == 0) || std::abs(us - loggedUs) * 4 > std::max(loggedUs, 1);
    if (ch1 || ch2 || ch3)
    {
        loggedUs = us;
        LOGI("BFI Presenter: game Reflex (Vulkan): low latency %s%s, frame limit %d us%s", mode ? "on" : "off", boost ? " + Boost" : "", us,
             us > 0 && g_active ? (g_vkOwnLimit.load() ? " -- applied at the game's Reflex sleep instead of in the driver" : " -- taken out of the driver") : "");
    }
    return rfx::GameSet(d, device, sc, info);   // the limit taken out, the mode off where it holds the game back
}
static VKAPI_ATTR VkResult VKAPI_CALL Bfi_LatencySleepNV(VkDevice device, VkSwapchainKHR sc, const VkLatencySleepInfoNV *info)
{
    DeviceData *d = GetDev(Key(device));
    if (!d || !d->LatencySleepNV) return VK_ERROR_DEVICE_LOST;
    if (!g_vkSleepSeen.exchange(true)) LOGI("BFI Presenter: game Reflex (Vulkan): the game calls its Reflex sleep");
    g_vkSleepSec.fetch_add(1);
    g_vkSleepLastT.store(Now());
    rfx::AtSleep(d, device, sc);
    // Frame limit at the game's sleep, as in the DX add-on: one rendered frame per (limit), i.e. with frame
    // generation one presented frame per strobe cycle. The driver's own limit would count the presenter's presents.
    int us = g_vkSleepLimitUs.load();
    // ReflexOwnLimit (test): the game's own Reflex frame limit (an in-game frame cap that goes through Reflex) is taken
    // out of the driver above, which would count the presenter's presents, and until 1.0.41 it was applied nowhere: the
    // game ran up to the presenter's cap instead. As in the DX add-on it is applied here, at the game's sleep; not with
    // frame generation (the automatic frame cap's limit paces that), and not after the game collapsed under a limit.
    if (us <= 0 && g_active && g_vkOwnLimit.load() && g_vkFgFactor.load() <= 1 && !g_vkRfxBad.load())
    {
        const int own = g_vkLlMinUs.load();
        if (own > 0) us = own;
        static int ownWas = 0;
        if ((own > 0) != (ownWas > 0) || (own > 0 && std::abs(own - ownWas) * 4 > std::max(ownWas, 1)))
        {
            ownWas = own;
            if (own > 0) LOGI("BFI Presenter: game Reflex (Vulkan): the game's own frame limit (%d us, %.1f fps) is applied at its Reflex sleep", own, 1e6 / own);
            else LOGI("BFI Presenter: game Reflex (Vulkan): the game's own frame limit is off");
        }
    }
    if (us > 0)
    {
        static double nextT = 0.0, phase = 0.0;
        const double iv = us * 1e-6, now = Now();
        if (nextT <= 0.0 || now > nextT + iv || nextT - now > 2.0 * iv) nextT = now;
        const int sh = g_vkSleepShiftUs.exchange(0);
        if (sh != 0) { nextT += sh * 1e-6; phase += sh * 1e-6; }
        // On the strobe-cycle grid (SleepLimitGrid, DX 1.0.39): the limit runs on the PC's clock and the display on its
        // own, and a whole number of strobe cycles in microseconds is never exact, so the frame starts drifted slowly
        // through the strobe cycle and every so often landed on the lit refresh's pick (bursts of repeated and skipped
        // frames). Each wake-up is placed at a fixed point of the presenter's strobe cycle instead.
        Swapchain *g = g_vkSleepGrid.load() ? GetSC(sc) : nullptr;
        if (g)
        {
            uint64_t c = 0; int sl = 0; double tick = 0.0;
            for (int i = 0; i < 4; i++)
            {
                c = g->ticks.load(); sl = g->tickSlot.load(); tick = g->tickT.load();
                if (g->ticks.load() == c) break;
            }
            const double per = g->period.load();
            const double cyc = per * std::max(1, g->strobeFrames.load());
            const double k = cyc > 0.0 ? iv / cyc : 0.0;
            const bool whole = k >= 0.9 && fabs(k - std::floor(k + 0.5)) * cyc < 0.0003;
            if (whole && tick > 0.0 && per > 0.0 && now - tick < 0.1)
            {
                const double cycStart = tick - sl * per;
                double ph = std::fmod(phase, cyc);
                if (ph < 0.0) ph += cyc;
                nextT = cycStart + ph + std::floor((nextT - cycStart - ph) / cyc + 0.5) * cyc;
                g_vkSleepPhaseUs.store((int)(ph * 1e6)); g_vkSleepPhaseT.store(now);
            }
        }
        SleepUntil(nextT);
        nextT += iv;
    }
    return d->LatencySleepNV(device, sc, info);
}

// ---------------------------------------------------------------- proc addr
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Bfi_GetDeviceProcAddr(VkDevice device, const char *name);
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Bfi_GetInstanceProcAddr(VkInstance instance, const char *name);

static PFN_vkVoidFunction DeviceHook(const char *name, DeviceData *d)
{
#define H(n, f) if (!strcmp(name, "vk" #n)) return (d && !d->n) ? nullptr : (PFN_vkVoidFunction)f;
    if (!strcmp(name, "vkGetDeviceProcAddr")) return (PFN_vkVoidFunction)Bfi_GetDeviceProcAddr;
    H(DestroyDevice, Bfi_DestroyDevice)
    if (!g_active) return nullptr;
    H(CreateSwapchainKHR, Bfi_CreateSwapchainKHR)
    H(DestroySwapchainKHR, Bfi_DestroySwapchainKHR)
    H(GetSwapchainImagesKHR, Bfi_GetSwapchainImagesKHR)
    H(AcquireNextImageKHR, Bfi_AcquireNextImageKHR)
    H(AcquireNextImage2KHR, Bfi_AcquireNextImage2KHR)
    H(QueuePresentKHR, Bfi_QueuePresentKHR)
    H(GetSwapchainStatusKHR, Bfi_GetSwapchainStatusKHR)
    H(ReleaseSwapchainImagesEXT, Bfi_ReleaseSwapchainImagesEXT)
    H(WaitForPresentKHR, Bfi_WaitForPresentKHR)
    H(QueueSubmit, Bfi_QueueSubmit)
    H(QueueSubmit2, Bfi_QueueSubmit2)
    H(QueueSubmit2KHR, Bfi_QueueSubmit2KHR)
    H(QueueBindSparse, Bfi_QueueBindSparse)
    H(QueueWaitIdle, Bfi_QueueWaitIdle)
    H(DeviceWaitIdle, Bfi_DeviceWaitIdle)
    H(GetDeviceQueue, Bfi_GetDeviceQueue)
    H(GetDeviceQueue2, Bfi_GetDeviceQueue2)
    H(SetLatencySleepModeNV, Bfi_SetLatencySleepModeNV)
    H(LatencySleepNV, Bfi_LatencySleepNV)
    // 1.0.60: the HUD probe (vulkan/bfi_hudprobe_vk.h) -- straight through while none runs
    H(CreateImage, vhp::CreateImage) H(DestroyImage, vhp::DestroyImage) H(CreateImageView, vhp::CreateImageView)
    H(DestroyImageView, vhp::DestroyImageView) H(CreateFramebuffer, vhp::CreateFramebuffer) H(DestroyFramebuffer, vhp::DestroyFramebuffer)
    H(BeginCommandBuffer, vhp::BeginCommandBuffer) H(CmdBeginRenderPass, vhp::CmdBeginRenderPass)
    H(CmdBeginRenderPass2, vhp::CmdBeginRenderPass2) H(CmdBeginRenderPass2KHR, vhp::CmdBeginRenderPass2KHR)
    H(CmdBeginRendering, vhp::CmdBeginRendering) H(CmdBeginRenderingKHR, vhp::CmdBeginRenderingKHR)
    H(CmdDraw, vhp::CmdDraw) H(CmdDrawIndexed, vhp::CmdDrawIndexed) H(CmdDrawIndirect, vhp::CmdDrawIndirect)
    H(CmdDrawIndexedIndirect, vhp::CmdDrawIndexedIndirect) H(CmdCopyImage, vhp::CmdCopyImage) H(CmdCopyImage2, vhp::CmdCopyImage2)
    H(CmdCopyImage2KHR, vhp::CmdCopyImage2KHR) H(CmdBlitImage, vhp::CmdBlitImage) H(CmdBlitImage2, vhp::CmdBlitImage2)
    H(CmdBlitImage2KHR, vhp::CmdBlitImage2KHR) H(CmdClearColorImage, vhp::CmdClearColorImage) H(CmdDispatch, vhp::CmdDispatch)
    // 1.0.60: the HUD capture (vulkan/bfi_hudcap_vk.h) -- the end of the game's render passes, and their layouts
    H(CmdEndRenderPass, hcv::CmdEndRenderPass) H(CmdEndRenderPass2, hcv::CmdEndRenderPass2) H(CmdEndRenderPass2KHR, hcv::CmdEndRenderPass2KHR)
    H(CmdEndRendering, hcv::CmdEndRendering) H(CmdEndRenderingKHR, hcv::CmdEndRenderingKHR)
    H(CreateRenderPass, hcv::CreateRenderPass) H(CreateRenderPass2, hcv::CreateRenderPass2) H(CreateRenderPass2KHR, hcv::CreateRenderPass2KHR)
#undef H
    return nullptr;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Bfi_GetDeviceProcAddr(VkDevice device, const char *name)
{
    DeviceData *d = GetDev(Key(device));
    if (!d) return nullptr;
    if (PFN_vkVoidFunction f = DeviceHook(name, d)) return f;
    return d->gdpa(device, name);
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Bfi_GetInstanceProcAddr(VkInstance instance, const char *name)
{
    InitProcess();
    if (!strcmp(name, "vkGetInstanceProcAddr")) return (PFN_vkVoidFunction)Bfi_GetInstanceProcAddr;
    if (!strcmp(name, "vkCreateInstance")) return (PFN_vkVoidFunction)Bfi_CreateInstance;
    if (!strcmp(name, "vkDestroyInstance")) return (PFN_vkVoidFunction)Bfi_DestroyInstance;
    if (!strcmp(name, "vkCreateDevice")) return (PFN_vkVoidFunction)Bfi_CreateDevice;
    if (!strcmp(name, "vkGetDeviceProcAddr")) return (PFN_vkVoidFunction)Bfi_GetDeviceProcAddr;
    if (!strcmp(name, "vkEnumerateDeviceExtensionProperties")) return (PFN_vkVoidFunction)Bfi_EnumerateDeviceExtensionProperties;
    if (!instance) return nullptr;
    InstanceData *id = GetInst(Key(instance));
    if (!id) return nullptr;
#ifdef _WIN32
    if (g_active && !strcmp(name, "vkCreateWin32SurfaceKHR") && id->CreateWin32SurfaceKHR)
        return (PFN_vkVoidFunction)Bfi_CreateWin32SurfaceKHR;
#endif
    if (g_active)
    {
        // device-level functions queried through the instance
        PFN_vkVoidFunction next = id->gipa(instance, name);
        if (next)
            if (PFN_vkVoidFunction f = DeviceHook(name, nullptr)) return f;
        return next;
    }
    return id->gipa(instance, name);
}

BFI_EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface *v)
{
    if (!v || v->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT) return VK_ERROR_INITIALIZATION_FAILED;
    if (v->loaderLayerInterfaceVersion >= 2)
    {
        v->pfnGetInstanceProcAddr = Bfi_GetInstanceProcAddr;
        v->pfnGetDeviceProcAddr = Bfi_GetDeviceProcAddr;
        v->pfnGetPhysicalDeviceProcAddr = nullptr;
    }
    if (v->loaderLayerInterfaceVersion > 2) v->loaderLayerInterfaceVersion = 2;
    return VK_SUCCESS;
}
BFI_EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL BFI_vkGetInstanceProcAddr(VkInstance i, const char *n) { return Bfi_GetInstanceProcAddr(i, n); }
BFI_EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL BFI_vkGetDeviceProcAddr(VkDevice d, const char *n) { return Bfi_GetDeviceProcAddr(d, n); }

// ---------------------------------------------------------------- ReShade settings window (Windows)
#ifdef _WIN32
#include <imgui.h>
#include <reshade.hpp>
#define BFI_OSD_RECT_DECLARED
#include "../common/bfi_osd.h"

extern "C" __declspec(dllexport) const char *NAME;
const char *NAME = "BFI Presenter (Vulkan)";
extern "C" __declspec(dllexport) const char *DESCRIPTION;
const char *DESCRIPTION = "Presenter-clocked black frame insertion for Vulkan games (implicit Vulkan layer).";

static const char *kOutputNames = "Auto\0SDR (sRGB)\0HDR scRGB\0HDR10 (PQ)\0";

// Width of a text in the overlay font. ReShade is built with MSVC, which returns ImVec2 (it has
// constructors) through a hidden pointer; MinGW expects it in registers, so a plain
// ImGui::CalcTextSize call through ReShade's function table crashes. Call it the MSVC way.
static float OverlayTextWidth(const char *text)
{
    typedef ImVec2 *(*CalcTextSizeMsvc)(ImVec2 *, const char *, const char *, bool, float);
    ImVec2 r(0.0f, 0.0f);
    reinterpret_cast<CalcTextSizeMsvc>(imgui_function_table_instance()->CalcTextSize)(&r, text, nullptr, false, -1.0f);
    return r.x;
}
// Width left on the current line, the same way (GetContentRegionAvail returns ImVec2 too).
static float OverlayAvailWidth()
{
    typedef ImVec2 *(*GetContentRegionAvailMsvc)(ImVec2 *);
    ImVec2 r(0.0f, 0.0f);
    reinterpret_cast<GetContentRegionAvailMsvc>(imgui_function_table_instance()->GetContentRegionAvail)(&r);
    return r.x;
}

// Ko-fi button at the bottom of the overlay. shell32 is loaded on the click only, so the add-on links nothing new.
static void OpenKofi()
{
    typedef HINSTANCE (WINAPI *PFN_ShellExecuteW)(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT);
    HMODULE sh = LoadLibraryW(L"shell32.dll");
    PFN_ShellExecuteW se = sh ? (PFN_ShellExecuteW)(void *)GetProcAddress(sh, "ShellExecuteW") : nullptr;
    if (se) se(nullptr, L"open", L"https://ko-fi.com/artzox", nullptr, nullptr, SW_SHOWNORMAL);
}
static void KofiButton()
{
    const char *kf = "Support on Ko-fi";
    const float w = OverlayTextWidth(kf) + ImGui::GetStyle().FramePadding.x * 2;   // not ImGui::CalcTextSize: MSVC return ABI (see OverlayTextWidth)
    ImGui::SameLine();
    const float room = OverlayAvailWidth();      // right-aligned when it fits on the line
    if (room > w) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + room - w);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.50f, 0.78f, 1));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.58f, 0.88f, 1));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.12f, 0.42f, 0.68f, 1));
    if (ImGui::Button(kf)) OpenKofi();
    ImGui::PopStyleColor(3);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("BFI Presenter is free. If it helps you, you can support its development on Ko-fi\n(ko-fi.com/artzox). Opens in your browser.");
}


// ReLimiter (a ReShade add-on, relimiter.addon64) paces the game with its own frame limiter, Present hooks and
// Reflex markers. In user reports (#26, #27) its limit stacked with the presenter's cap, and its G-SYNC detection
// kept switching DLSS-G's mode, locking frame generation at ~30 fps (Control) until G-SYNC was off for the game. ReShade may load it after this
// add-on, so it is looked for every few seconds until found; the overlay and the log then say so.
static bool RelimiterLoaded()
{
    static bool found = false;
    static double nextT = 0.0;
    if (found) return true;
    const double t = Now();
    if (t < nextT) return false;
    nextT = t + 3.0;
    static const char *k[] = { "relimiter.addon64", "relimiter.addon32", "relimiter.addon", "relimiter.dll" };
    for (const char *n : k)
    {
        HMODULE m = GetModuleHandleA(n);
        if (!m) continue;
        char path[MAX_PATH] = "";
        GetModuleFileNameA(m, path, MAX_PATH);
        LOGW("BFI Presenter: ReLimiter is loaded (%s). Its frame limit stacks with the presenter's frame cap, its "
             "G-SYNC handling can switch DLSS frame generation's mode back and forth (Control: a ~30 fps lock until "
             "G-SYNC was turned off for the game), and its smoothness reading looks worse than the screen because the "
             "presenter holds each frame for its flash. Remove it from this game's folder, or turn its limiter off, and "
             "use the presenter's frame cap.", path);
        found = true;
        return true;
    }
    return false;
}

// The in-game OSD (common/bfi_osd.h), every frame through ReShade's overlay event.
// FrameWarpStillBeforeEffects (1.0.48, as DX's dx/bfi_prefx.h): reshade_begin_effects -- the game's frame, before ReShade's
// effects, copied into the swap chain's `clean` image on ReShade's command buffer (the back buffer is in
// COLOR_ATTACHMENT_OPTIMAL there, as ReShade has it for its effects). 64-bit: ReShade's back buffer call returns its
// resource through a hidden pointer (MSVC), called through the vtable as ReShade expects.
static bool on_open_overlay(reshade::api::effect_runtime *, bool open, reshade::api::input_source) { g_rsOverlayOpen = open; return false; }
#ifdef _WIN64
// The game's frame as it is now, into the swap chain's `clean` image (on ReShade's command buffer). present: ReShade has the
// back buffer in the present layout there (reshade_overlay), else as a render target (its effects).
static bool CopyClean(reshade::api::effect_runtime *rt, reshade::api::command_list *cmd, bool present, Swapchain **out)
{
    const VkImageLayout bl = present ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    Swapchain *sc = GetSC((VkSwapchainKHR)rt->get_native());
    if (!sc || !sc->clean || !sc->d) return false;
    typedef reshade::api::resource *(*Fn)(reshade::api::effect_runtime *self, reshade::api::resource *ret, uint32_t index);
    reshade::api::resource r = {};
    void **vt = *reinterpret_cast<void ***>(rt);
    reinterpret_cast<Fn>(vt[5])(rt, &r, rt->get_current_back_buffer_index());
    VkImage bb = (VkImage)r.handle;
    bool ours = false;
    for (uint32_t i = 0; i < sc->nVirt; i++) if (sc->virt[i] == bb) ours = true;
    if (!ours) return false;                                  // not one of the stand-in images the game renders to
    DeviceData *d = sc->d;
    VkCommandBuffer cb = (VkCommandBuffer)cmd->get_native();
    VkImageMemoryBarrier b[2] = {
        ImgBarrier(bb, bl, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
        ImgBarrier(sc->clean, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT) };
    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
    VkImageCopy ic = {};
    ic.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    ic.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    ic.extent = { sc->extent.width, sc->extent.height, 1 };
    d->CmdCopyImage(cb, bb, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sc->clean, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &ic);
    b[0] = ImgBarrier(bb, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, bl, VK_ACCESS_TRANSFER_READ_BIT,
                      VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    b[1] = ImgBarrier(sc->clean, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
    *out = sc;
    return true;
}
#endif
// 1.0.77, ReShade's window (as DX, dx/bfi_prefx.h on_overlay): while it is open, the frame right before ReShade draws it, with
// the effects on it, instead of the one from before them: where the finished frame differs, it is a window -- never moved.
static void on_overlay_window(reshade::api::effect_runtime *rt)
{
#ifdef _WIN64
    if (!g_rsOverlayOpen.load() || !rt || !g_shared.frameWarp || !g_shared.warpStillPre) return;
    if (g_status.warpOn == 1 && !g_status.ipCan) return;
    reshade::api::command_queue *q = rt->get_command_queue();
    reshade::api::command_list *cmd = q ? q->get_immediate_command_list() : nullptr;
    Swapchain *sc = nullptr;
    if (!cmd || !CopyClean(rt, cmd, true, &sc)) return;
    sc->preCaptured = true; sc->preCapturedWin = true;
    static bool told = false;
    if (!told) { told = true; LOGI("BFI Presenter: frame warp: ReShade's window open -- kept still, found with the frame from before it is drawn"); }
#else
    (void)rt;
#endif
}
static void on_begin_effects(reshade::api::effect_runtime *rt, reshade::api::command_list *cmd, reshade::api::resource_view, reshade::api::resource_view)
{
#ifdef _WIN64
    if (!rt || !cmd || !g_shared.frameWarp || !g_shared.warpStillPre) return;
    if (g_status.warpOn == 1 && !g_status.ipCan) return;   // frame warp waits (frame rate outside its range): nothing is moved (as DX 1.0.50)
    {
        static int on = -1;
        static unsigned n = 0;
        if (on < 0 || (n++ % 60) == 0)
        {
            int k = 0;
            rt->enumerate_techniques(nullptr, [&](reshade::api::effect_runtime *r, reshade::api::effect_technique t) { if (r->get_technique_state(t)) k++; });
            on = k;
        }
        if (on == 0) return;
    }
    Swapchain *sc = nullptr;
    if (!CopyClean(rt, cmd, false, &sc)) return;
    sc->preCapturedWin = false;
    sc->preCaptured = true;
    static bool logged = false;
    if (!logged) { logged = true; LOGI("BFI Presenter: frame warp: what stands still is found in the frame from before ReShade's effects"); }
#else
    (void)rt; (void)cmd;
#endif
}

// CRT hand-off (CrtStandaloneHandoff, 1.0.54 test; bfi_crt_vk.h; as DX's dx/bfi_crt.h on_finish): at
// reshade_finish_effects, CRT-Standalone's switches and settings for this frame, and its halation, glow and wide glow
// textures copied into the swap chain's crtCur on ReShade's command buffer.
namespace crtvk
{
#ifdef _WIN64
using namespace reshade::api;
static const char *const kEffect = "CRT-Standalone.fx";
static const char *const kTexName[3] = { "crt_halation_v_tex", "crt_glow_v_tex", "crt_glow_wide_v_tex" };
struct Def { const char *name; int def; };
// the switches, with CRT-Standalone 1.7.0's defaults (ReShade reports only those set in the preset or globally)
static const Def kDefs[] = {
    { "BFI_PRESENTER_HANDOFF", 0 }, { "PIPELINE", 0 }, { "ENABLE_MASK", 1 }, { "ENABLE_BEAM_MODULATION", 1 },
    { "ENABLE_HALATION", 1 }, { "ENABLE_GLOW", 1 }, { "ENABLE_VIGNETTE", 1 }, { "ENABLE_CORNER_ROUND", 0 },
    { "ENABLE_BURNIN_PHASE", 1 }, { "ENABLE_BURNIN_ORBIT", 1 }, { "ENABLE_INTERLACE", 0 }, { "ENABLE_SCANLINE_SS", 0 },
    { "ENABLE_DECAY", 0 }, { "ENABLE_PREBLUR", 1 }, { "ENABLE_GEOMETRY", 0 }, { "SCANLINE_REFERENCE_HEIGHT", 0 },
    { "ENABLE_SHARPEN", 1 }, { "ENABLE_SCANLINE_SOFTEN", 1 }, { "ENABLE_GRAIN", 1 }, { "ENABLE_NOISE_FLOOR", 0 },
    { "ENABLE_GAMUT_EXPAND", 0 },
};
static const int kDefN = (int)(sizeof(kDefs) / sizeof(kDefs[0]));
static int DefAt(const int *vals, const char *name) { for (int i = 0; i < kDefN; i++) if (!strcmp(kDefs[i].name, name)) return vals[i]; return 0; }
// ReShade's calls that return a handle or struct return it through a hidden pointer after `this` (MSVC); MinGW expects
// a register for small ones. Called through the vtable as ReShade expects (as dx/bfi_crt.h).
template <class PMF> static size_t Slot(PMF pmf)
{
    uintptr_t raw[2] = {};
    memcpy(raw, &pmf, sizeof(raw) < sizeof(pmf) ? sizeof(raw) : sizeof(pmf));
    return (raw[0] - 1) / sizeof(void *);
}
static effect_uniform_variable FindUniform(effect_runtime *rt, const char *effect, const char *name)
{
    typedef effect_uniform_variable *(*Fn)(const effect_runtime *, effect_uniform_variable *, const char *, const char *);
    static const size_t k = Slot(&effect_runtime::find_uniform_variable);
    effect_uniform_variable v = { 0 };
    reinterpret_cast<Fn>((*reinterpret_cast<void ***>(rt))[k])(rt, &v, effect, name);
    return v;
}
static effect_texture_variable FindTexture(effect_runtime *rt, const char *effect, const char *name)
{
    typedef effect_texture_variable *(*Fn)(const effect_runtime *, effect_texture_variable *, const char *, const char *);
    static const size_t k = Slot(&effect_runtime::find_texture_variable);
    effect_texture_variable v = { 0 };
    reinterpret_cast<Fn>((*reinterpret_cast<void ***>(rt))[k])(rt, &v, effect, name);
    return v;
}
static resource ResourceFromView(device *dev, resource_view view)
{
    typedef resource *(*Fn)(const device *, resource *, resource_view);
    static const size_t k = Slot(&device::get_resource_from_view);
    resource r = { 0 };
    reinterpret_cast<Fn>((*reinterpret_cast<void ***>(dev))[k])(dev, &r, view);
    return r;
}
static resource_desc ResourceDesc(device *dev, resource r)
{
    typedef resource_desc *(*Fn)(const device *, resource_desc *, resource);
    static const size_t k = Slot(&device::get_resource_desc);
    resource_desc dsc = {};
    reinterpret_cast<Fn>((*reinterpret_cast<void ***>(dev))[k])(dev, &dsc, r);
    return dsc;
}
static VkFormat VkFmt(format f)
{
    switch (f)
    {
    case format::r16g16b16a16_float: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case format::r8g8b8a8_unorm: return VK_FORMAT_R8G8B8A8_UNORM;
    case format::b8g8r8a8_unorm: return VK_FORMAT_B8G8R8A8_UNORM;
    case format::r10g10b10a2_unorm: return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    case format::r11g11b10_float: return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    case format::r32g32b32a32_float: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case format::r16g16_float: return VK_FORMAT_R16G16_SFLOAT;
    case format::r16_float: return VK_FORMAT_R16_SFLOAT;
    case format::r8_unorm: return VK_FORMAT_R8_UNORM;
    default: return VK_FORMAT_UNDEFINED;
    }
}
static int DefValue(effect_runtime *rt, const Def &d)
{
    char v[64] = ""; size_t n = sizeof(v);
    if (rt->get_preprocessor_definition_for_effect(kEffect, d.name, v, &n) && v[0]) return atoi(v);
    n = sizeof(v); v[0] = 0;
    if (rt->get_preprocessor_definition(d.name, v, &n) && v[0]) return atoi(v);
    return d.def;
}
// ReShade's performance mode compiles the settings in as constants: then taken from the preset (as DX)
static std::map<std::string, std::vector<float>> presetVals;
static std::string presetPath;
static FILETIME presetTime = {};
static double presetChecked = -1.0;
static void ReadPreset(effect_runtime *rt)
{
    const double t = Now();
    if (presetChecked >= 0.0 && t - presetChecked < 0.5) return;
    presetChecked = t;
    char path[1024] = ""; size_t n = sizeof(path);
    rt->get_current_preset_path(path, &n);
    WIN32_FILE_ATTRIBUTE_DATA fa = {};
    if (!path[0] || !GetFileAttributesExA(path, GetFileExInfoStandard, &fa)) { presetVals.clear(); presetPath.clear(); return; }
    if (presetPath == path && CompareFileTime(&fa.ftLastWriteTime, &presetTime) == 0) return;
    presetPath = path; presetTime = fa.ftLastWriteTime;
    presetVals.clear();
    FILE *f = fopen(path, "rb");
    if (!f) return;
    char line[4096];
    bool in = false;
    while (fgets(line, sizeof(line), f))
    {
        char *e = line + strlen(line);
        while (e > line && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
        char *b = line;
        while (*b == ' ' || *b == '\t') b++;
        if (*b == '[') { in = _stricmp(b, "[CRT-Standalone.fx]") == 0; continue; }
        if (!in) continue;
        char *eq = strchr(b, '=');
        if (!eq) continue;
        *eq = 0;
        std::string key(b);
        while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.pop_back();
        std::vector<float> v;
        for (char *c = eq + 1; *c;)
        {
            while (*c == ' ' || *c == ',') c++;
            if (!*c) break;
            if (!_strnicmp(c, "true", 4)) { v.push_back(1.0f); c += 4; continue; }
            if (!_strnicmp(c, "false", 5)) { v.push_back(0.0f); c += 5; continue; }
            char *end = nullptr;
            const float x = strtof(c, &end);
            if (end == c) break;
            v.push_back(x); c = end;
        }
        if (!v.empty()) presetVals[key] = v;
    }
    fclose(f);
}
// A switch that is off, given its off value instead (the passes are compiled with every switch on)
static void SetParam(float *p, const char *name, float v) { const int i = ParamIndex(name); if (i >= 0) p[i * 4] = v; }
static void SwitchesOff(float *p, const int *vals)
{
    if (!DefAt(vals, "ENABLE_MASK")) { SetParam(p, "crt_mask_strength", 0.0f); SetParam(p, "crt_mask_boost", 1.0f); SetParam(p, "crt_phosphor_dot", 0.0f); }
    if (!DefAt(vals, "ENABLE_BURNIN_PHASE")) SetParam(p, "crt_burnin_phase_amp", 0.0f);
    if (!DefAt(vals, "ENABLE_BURNIN_ORBIT")) SetParam(p, "crt_burnin_orbit_radius", 0.0f);
    if (!DefAt(vals, "ENABLE_INTERLACE")) SetParam(p, "crt_interlace_strength", 0.0f);
    if (!DefAt(vals, "ENABLE_VIGNETTE")) SetParam(p, "crt_vignette_strength", 0.0f);
    if (!DefAt(vals, "ENABLE_CORNER_ROUND")) { SetParam(p, "crt_corner_shadow", 0.0f); SetParam(p, "crt_corner_size", 0.0f); SetParam(p, "crt_corner_border", 0.0f); }
    if (!DefAt(vals, "ENABLE_HALATION")) SetParam(p, "crt_halation_strength", 0.0f);
    if (!DefAt(vals, "ENABLE_GLOW")) { SetParam(p, "crt_glow_strength", 0.0f); SetParam(p, "crt_glow_wide_strength", 0.0f); }
    if (!DefAt(vals, "ENABLE_SHARPEN")) SetParam(p, "crt_sharpen_strength", 0.0f);
    if (!DefAt(vals, "ENABLE_SCANLINE_SOFTEN")) SetParam(p, "crt_soften_strength", 0.0f);
    if (!DefAt(vals, "ENABLE_GRAIN")) SetParam(p, "crt_grain_intensity", 0.0f);
    if (!DefAt(vals, "ENABLE_NOISE_FLOOR")) SetParam(p, "crt_noise_floor", 0.0f);
    if (!DefAt(vals, "ENABLE_GAMUT_EXPAND")) SetParam(p, "crt_gamut_expand_strength", 0.0f);
}
// A copy of ReShade's texture r (in SHADER_READ_ONLY_OPTIMAL between its passes, left so) into crtCur[k], on its command buffer
static bool CopyCur(DeviceData *d, Swapchain *sc, VkCommandBuffer cb, int k, VkImage r, VkFormat f, uint32_t w, uint32_t h)
{
    if (sc->crtCur[k] && (sc->crtFmt[k] != f || sc->crtW[k] != w || sc->crtH[k] != h))
    {
        static bool logged = false;
        if (!logged) { logged = true; LOGW("BFI Presenter: CRT hand-off: CRT-Standalone's textures changed size -- off until the swap chain is made again"); }
        sc->crtCurFailed = true;
        return false;
    }
    const bool fresh = !sc->crtCur[k];
    if (fresh)
    {
        VkImageCreateInfo ici = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
        ici.imageType = VK_IMAGE_TYPE_2D; ici.format = f; ici.extent = { w, h, 1 }; ici.mipLevels = 1; ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT; ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ici.sharingMode = d->families.size() > 1 ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;
        ici.queueFamilyIndexCount = d->families.size() > 1 ? (uint32_t)d->families.size() : 0;
        ici.pQueueFamilyIndices = d->families.size() > 1 ? d->families.data() : nullptr;
        if (!CreateImageMem(d, ici, &sc->crtCur[k], &sc->crtCurMem[k])) { sc->crtCurFailed = true; return false; }
        sc->crtFmt[k] = f; sc->crtW[k] = w; sc->crtH[k] = h;
    }
    VkImageMemoryBarrier b[2] = {
        ImgBarrier(r, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
        ImgBarrier(sc->crtCur[k], fresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT) };
    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
    VkImageCopy ic = {};
    ic.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    ic.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    ic.extent = { w, h, 1 };
    d->CmdCopyImage(cb, r, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sc->crtCur[k], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &ic);
    b[0] = ImgBarrier(r, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT);
    b[1] = ImgBarrier(sc->crtCur[k], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
    return true;
}
static void on_finish(effect_runtime *rt, command_list *cmd, resource_view, resource_view)
{
    if (!rt || !cmd || !g_shared.crtHandoff) { if (!g_shared.crtHandoff) state = 0; return; }
    Swapchain *sc = GetSC((VkSwapchainKHR)rt->get_native());
    if (!sc || !sc->d) return;
    bool on = false;
    rt->enumerate_techniques(kEffect, [&](effect_runtime *r, effect_technique t) { if (r->get_technique_state(t)) on = true; });
    int vals[kDefN];
    for (int i = 0; i < kDefN; i++) vals[i] = DefValue(rt, kDefs[i]);
    int st = (!on || DefAt(vals, "BFI_PRESENTER_HANDOFF") != 1) ? 1 : 2;
    // 1.0.58: PIPELINE 1/2 for HDR games; the shader's PIPELINE must be the one for this game's frames
    // 1.0.62: or 0 -- its SDR code on the HDR frame, as the shader itself draws it then (less accurate, cheaper)
    const int wantPipe = CrtPipeFor(sc);
    const int shPipe = DefAt(vals, "PIPELINE");
    if (st == 2 && DefAt(vals, "ENABLE_SCANLINE_SS") != 0) st = -1;
    else if (st == 2 && shPipe != wantPipe && shPipe != 0) st = -3;
    shaderPipe = shPipe;
    if (st == 2 && sc->crtCurFailed) st = -2;
    static int lastState = -9;
    if (st != lastState)
    {
        lastState = st;
        if (st == 2) LOGI("BFI Presenter: CRT-Standalone hands its mask and scanlines to the presenter -- drawn after frame warp%s",
                          wantPipe >= 1 && shPipe == 0 ? wantPipe == 2 ? " (HDR10 frames, PIPELINE 0: PIPELINE 2 is more accurate, at some GPU time)"
                                                                       : " (scRGB frames, PIPELINE 0: PIPELINE 1 is more accurate, at some GPU time)" : "");
        else if (st == 1) LOGI("BFI Presenter: CRT hand-off on, but CRT-Standalone %s", on ? "doesn't hand off (BFI_PRESENTER_HANDOFF=1 in its preprocessor definitions)" : "isn't on");
        else if (st == -1) LOGW("BFI Presenter: CRT hand-off: not with CRT-Standalone's ENABLE_SCANLINE_SS=1 yet -- the shader's own pass is needed");
        else if (st == -3) LOGW("BFI Presenter: CRT hand-off: CRT-Standalone's PIPELINE is %d, but this game's frames are %s (PIPELINE %d) -- "
                                "the pattern isn't drawn by the presenter; set PIPELINE to %d", DefAt(vals, "PIPELINE"),
                                wantPipe == 2 ? "HDR10" : wantPipe == 1 ? "scRGB" : "SDR", wantPipe, wantPipe);
        if (st == 2 && DefAt(vals, "ENABLE_DECAY") && DefAt(vals, "ENABLE_INTERLACE"))
            LOGI("BFI Presenter: CRT hand-off: ENABLE_DECAY's interlace timing isn't followed (each frame alternates the field)");
    }
    state = st;
    if (st != 2) { sc->crtCurOk = false; return; }

    float p[kCrtSlots * 4] = {};
    bool presetRead = false;
    for (int i = 0; i < kCrtParamN; i++)
    {
        float *o = &p[i * 4];
        const char *name = kCrtParams[i].name;
        if (!strcmp(name, "CRT_TIMER") || !strcmp(name, "crt_timer")) { o[0] = (float)(fmod(Now(), 86400.0) * 1000.0); continue; }
        if (!strcmp(name, "FRAMECOUNT")) { static uint32_t fc = 0; o[0] = (float)(fc++ & 0xFFFFFF); continue; }
        effect_uniform_variable v = FindUniform(rt, kEffect, name);
        if (!v.handle)
        {
            if (!presetRead) { ReadPreset(rt); presetRead = true; }
            auto it = presetVals.find(name);
            for (int j = 0; j < 4; j++) o[j] = (it != presetVals.end() && j < (int)it->second.size()) ? it->second[j] : kCrtParams[i].def[j];
            continue;
        }
        switch (kCrtParams[i].type)
        {
        case 'f': rt->get_uniform_value_float(v, o, 1); break;
        case '2': rt->get_uniform_value_float(v, o, 2); break;
        case '3': rt->get_uniform_value_float(v, o, 3); break;
        case '4': rt->get_uniform_value_float(v, o, 4); break;
        case 'i': { int32_t x = 0; rt->get_uniform_value_int(v, &x, 1); o[0] = (float)x; break; }
        case 'u': { uint32_t x = 0; rt->get_uniform_value_uint(v, &x, 1); o[0] = (float)x; break; }
        case 'b': { bool x = false; rt->get_uniform_value_bool(v, &x, 1); o[0] = x ? 1.0f : 0.0f; break; }
        }
    }
    SwitchesOff(p, vals);
    // the halation and glow textures: ReShade's own, rendered this frame (a texture compiled out: none, its strength is 0)
    DeviceData *d = sc->d;
    device *dev = rt->get_device();
    VkCommandBuffer cb = (VkCommandBuffer)cmd->get_native();
    bool ok = dev != nullptr && cb != VK_NULL_HANDLE;
    bool has[3] = {};
    for (int k = 0; ok && k < 3; k++)
    {
        effect_texture_variable tv = FindTexture(rt, kEffect, kTexName[k]);
        resource_view srv = { 0 }, srgb = { 0 };
        if (tv.handle) rt->get_texture_binding(tv, &srv, &srgb);
        const resource r = srv.handle ? ResourceFromView(dev, srv) : resource{ 0 };
        if (!r.handle) continue;
        const resource_desc rd = ResourceDesc(dev, r);
        const VkFormat f = VkFmt(rd.texture.format);
        if (f == VK_FORMAT_UNDEFINED || rd.texture.samples > 1)
        {
            static bool logged = false;
            if (!logged) { logged = true; LOGW("BFI Presenter: CRT hand-off: CRT-Standalone's %s has a format the hand-off doesn't copy yet (%u)", kTexName[k], (unsigned)rd.texture.format); }
            ok = false; break;
        }
        has[k] = CopyCur(d, sc, cb, k, (VkImage)r.handle, f, rd.texture.width, rd.texture.height);
        if (!has[k]) ok = false;
    }
    {
        std::lock_guard<std::mutex> l(lk);
        memcpy(params, p, sizeof(params) - 4 * sizeof(float) * (kCrtSlots - kCrtParamN));   // the frame size slots are the presenter's
        beam = DefAt(vals, "ENABLE_BEAM_MODULATION") ? 1 : 0;
        refH = DefAt(vals, "SCANLINE_REFERENCE_HEIGHT");
    }
    if (!sc->crtSlotsMade) for (int k = 0; k < 3; k++) sc->crtCurHas[k] = has[k];
    // 1.0.58-t4: ReShade's window closed for 5 s -- the copies made for it freed (see Swapchain::crtBaseRetiring)
    if (!g_rsOverlayOpen.load())
    {
        const double tn = Now();
        if ((sc->crtBaseMade || sc->crtBaseCur) && !sc->crtBaseRetiring)
        {
            if (sc->crtBaseClosedT == 0.0) sc->crtBaseClosedT = tn;
            else if (tn - sc->crtBaseClosedT > 5.0)
            {
                sc->crtBaseMade = false;                // the presenter's next sets go without them
                sc->crtBaseCurOk = false;
                for (uint32_t s = 0; s < kStage; s++) sc->crtBaseOk[s] = false;
                sc->crtBaseRetireGen = ++sc->crtBaseGen;
                sc->crtBaseRetiring = true; sc->crtBaseRetireT = tn;
            }
        }
        else if (sc->crtBaseRetiring && sc->crtBaseGenAck.load() == sc->crtBaseRetireGen && tn - sc->crtBaseRetireT > 1.0)
        {
            crtvk::DestroyBase(d, sc);
            sc->crtBaseRetiring = false; sc->crtBaseClosedT = 0.0;
            LOGI("BFI Presenter: CRT hand-off: the copies made for ReShade's window freed (closed for 5 s)");
        }
    }
    else sc->crtBaseClosedT = 0.0;
    // h4: ReShade's window open -- the finished frame as it is now (its window is drawn on it after this)
    if (ok && g_rsOverlayOpen.load() && !sc->crtBaseCurFailed && !sc->crtBaseRetiring)
    {
        typedef resource *(*Fn)(effect_runtime *self, resource *ret, uint32_t index);
        resource r = {};
        void **vt = *reinterpret_cast<void ***>(rt);
        reinterpret_cast<Fn>(vt[5])(rt, &r, rt->get_current_back_buffer_index());
        const VkImage bb = (VkImage)r.handle;
        bool ours = false;
        for (uint32_t i = 0; i < sc->nVirt; i++) if (sc->virt[i] == bb) ours = true;
        if (ours)
        {
            const bool fresh = !sc->crtBaseCur;
            if (fresh)
            {
                VkImageCreateInfo ici = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
                ici.imageType = VK_IMAGE_TYPE_2D; ici.format = sc->format; ici.extent = { sc->extent.width, sc->extent.height, 1 };
                ici.mipLevels = 1; ici.arrayLayers = 1; ici.samples = VK_SAMPLE_COUNT_1_BIT; ici.tiling = VK_IMAGE_TILING_OPTIMAL;
                ici.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                ici.sharingMode = d->families.size() > 1 ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;
                ici.queueFamilyIndexCount = d->families.size() > 1 ? (uint32_t)d->families.size() : 0;
                ici.pQueueFamilyIndices = d->families.size() > 1 ? d->families.data() : nullptr;
                if (!CreateImageMem(d, ici, &sc->crtBaseCur, &sc->crtBaseCurMem))
                {
                    sc->crtBaseCurFailed = true;
                    LOGW("BFI Presenter: CRT hand-off: no texture for the frame before ReShade's window -- it gets the pattern");
                }
            }
            if (sc->crtBaseCur)
            {
                VkImageMemoryBarrier b[2] = {
                    ImgBarrier(bb, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
                    ImgBarrier(sc->crtBaseCur, fresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT) };
                d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
                VkImageCopy ic = {};
                ic.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                ic.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                ic.extent = { sc->extent.width, sc->extent.height, 1 };
                d->CmdCopyImage(cb, bb, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sc->crtBaseCur, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &ic);
                b[0] = ImgBarrier(bb, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT,
                                  VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
                b[1] = ImgBarrier(sc->crtBaseCur, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
                d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
                sc->crtBaseCurOk = true;
            }
        }
        else
        {
            static bool logged = false;
            if (!logged) { logged = true; LOGW("BFI Presenter: CRT hand-off: ReShade's back buffer isn't one of the layer's -- its window gets the pattern"); }
        }
    }
    static bool texLogged = false;
    if (!texLogged && ok)
    {
        texLogged = true;
        LOGI("BFI Presenter: CRT hand-off: CRT-Standalone's textures: halation %s, glow %s, wide glow %s", has[0] ? "found" : "none",
             has[1] ? "found" : "none", has[2] ? "found" : "none");
    }
    sc->crtCurOk = ok;
}
#else
static void on_finish(reshade::api::effect_runtime *, reshade::api::command_list *, reshade::api::resource_view, reshade::api::resource_view) {}
#endif
} // namespace crtvk

static void on_osd(reshade::api::effect_runtime *rt)
{
    // One runtime only (ImGui's context is shared between ReShade's runtimes; see the DX add-on): the first that draws,
    // another after it has been quiet for a second.
    {
        static std::atomic<void *> s_rt{nullptr};
        static std::atomic<double> s_rtT{0.0};
        const double now = Now();
        if (s_rt.load() && s_rt.load() != (void *)rt && now - s_rtT.load() < 1.0) return;
        s_rt.store((void *)rt); s_rtT.store(now);
    }
    OsdData d;
    bool on; int corner, graph, loads; float scale;
    {
        std::lock_guard<std::mutex> l(g_cfgLock);
        on = g_shared.osd != 0; corner = g_shared.osdCorner; graph = g_shared.osdGraph; loads = g_shared.osdLoads; scale = g_shared.osdScale;
        d.gameFps = g_status.gameFps; d.refreshHz = g_status.refreshHz; d.frames = g_shared.frames;
        d.lost = g_status.frameSkips; d.repeated = g_status.frameRepeats; d.missed = g_status.late; d.now = Now();
        d.paused = g_status.hitchPaused; d.bfiOn = g_shared.enabled != 0 && g_status.running;
        d.warpOn = g_status.warpOn; d.warped = g_status.warpCycles; d.warpAhead = g_status.warpAvg;
        d.ipNow = g_status.ipNow; d.ipCan = g_status.ipCan; d.ipBetween = g_status.ipBetween;
        d.vramUse = g_status.vramUse; d.vramBudget = g_status.vramBudget;   // (BFI Presenter's own share isn't counted here)
        d.gpuLoad = g_status.gpuLoad;
        d.queueAhead = !g_shared.pacing ? 0 : g_shared.queueAhead == 1 ? 1 : (g_shared.queueAhead == 2 && g_status.qaAuto) ? 2 : 0;
    }
    if (on) Osd::Draw(d, corner, graph != 0, loads != 0, scale);
}

static void draw_overlay(reshade::api::effect_runtime *)
{
    Status st;
    Settings s;
    uint32_t cfgGen;
    {
        std::lock_guard<std::mutex> l(g_cfgLock);
        st = g_status;
        s = g_shared;
        cfgGen = g_cfgGen.load();
    }
    const Settings before = s;
    const ImVec4 kRed(1.0f, 0.4f, 0.3f, 1.0f), kAmber(1.0f, 0.75f, 0.2f, 1.0f);

    // ================================================================ header
    ImGui::TextDisabled("BFI Presenter (Vulkan layer) v" BFI_VERSION);
    bool en = s.enabled != 0;
    if (ImGui::Checkbox("BFI enabled (Ctrl+Shift+B)", &en)) s.enabled = en ? 1 : 0;
    // The status line and the warnings sit in a box of fixed height (kStatusLines lines; it scrolls if more are
    // showing), so the controls below don't move up and down when they change.
    {
        const int kStatusLines = 7;
        const float h = ImGui::GetTextLineHeightWithSpacing() * kStatusLines + ImGui::GetStyle().WindowPadding.y;
        const ImVec2 box(0.0f, h);
        ImGui::BeginChild("##status", box, 0, 0);
    if (st.managed) ImGui::TextWrapped("%s", st.reason);
    else            ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "%s", st.reason);
    // 1.0.57 (as DX): how busy the GPU is, and how often the presenter's refreshes waited behind GPU work for over a refresh
    if (st.managed && st.gpuLoad >= 0.0)
    {
        char gw[160] = "";
        if (st.gpuStalls > 0)
            snprintf(gw, sizeof(gw), "; refreshes held up by GPU work: %d in the last 10 s (up to %.0f ms)", st.gpuStalls, st.gpuWaitMax);
        ImGui::PushStyleColor(ImGuiCol_Text, st.gpuStalls > 0 || st.gpuLoad >= 97.0 ? kAmber : ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        if (st.gpuGame >= 0.0) ImGui::TextWrapped("GPU %.0f %% (the game %.0f %%)%s", st.gpuLoad, st.gpuGame, gw);
        else ImGui::TextWrapped("GPU %.0f %%%s", st.gpuLoad, gw);
        ImGui::PopStyleColor();
    }

    // ================================================================ warnings (only when something needs attention)
    if (RelimiterLoaded())
        ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f),
                           "ReLimiter is loaded. Its frame limit stacks with the presenter's cap, its G-SYNC handling can switch\n"
                           "frame generation's mode back and forth (a ~30 fps lock), and its smoothness reading looks worse than\n"
                           "the screen (the presenter holds each frame for its flash). Remove relimiter.addon64 from the game's\n"
                           "folder, or turn its limiter off, and use the presenter's frame cap.");
    if (st.layerOrder == 2)
        ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "The layer is ABOVE ReShade (presents come from %s).\n"
                           "Re-run install_vulkan_layer.bat so it is registered after ReShade.", st.caller);
    if (st.managed)
    {
        if (st.vramOver)
            ImGui::TextColored(kRed, "The game uses more video memory than Windows gives it (%.0f of %.0f MB): the GPU stalls,\n"
                               "presentation slows, frame generation drops frames. Lower its texture or memory settings.",
                               st.vramUse, st.vramBudget);
        // 1.0.60: 4 presenter buffers while over the budget (Returnal): offer 3 back, one full-size image less.
        if (st.vramOver && s.presBuffers == 4 && st.realImages >= 4)
        {
            ImGui::TextColored(kRed, "The presenter runs 4 buffers: 3 free one full-size image (about 33 MB at 4K, 66 MB in HDR).");
            if (ImGui::SmallButton("Use 3 presenter buffers")) { s.presBuffers = 3; SaveKey("PresenterBuffers", "3"); }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Applies when the swap chain is next created: change the resolution or display mode\nonce (and back), or restart the game.");
        }
        if (st.limitSuspect)
            ImGui::TextColored(kRed, "Something holds the presenter below the display's refresh rate: a frame limiter, VRR (G-SYNC)\n"
                               "or Windows' dynamic refresh rate. Turn off the RTSS limit and NVIDIA's Max Frame Rate (global and for\n"
                               "this exe), G-SYNC for this game, and Dynamic refresh rate in Windows' display settings.");
#ifdef _WIN32
        {
            // System check: power plan, GPUs, displays (the displays note only while refreshes are missed).
            std::string always, withFlashes;
            SysCheck::Lines(g_sysCheck.Get(), always, withFlashes);
            ImGui::PushStyleColor(ImGuiCol_Text, kAmber);
            if (!always.empty()) ImGui::TextWrapped("%s", always.c_str());
            if (!withFlashes.empty() && st.flashHint && s.enabled) ImGui::TextWrapped("%s", withFlashes.c_str());
            ImGui::PopStyleColor();
        }
#endif
        // The game's own clock a little off the display's (ICO: 59.94 fps on 120.00 Hz): the cause of its flashes,
        // so it comes before the flash hints.
        if (st.driftOn)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, kAmber);
            ImGui::TextWrapped("The game runs at %.2f fps on a clock of its own, the display at %.2f Hz: its frames drift against the "
                               "strobe cycle (a slip about every %.0f s, with stutter and flashes). Set the display to %.2f Hz for "
                               "this game.", st.driftFps, st.driftHz, st.driftSlip, st.driftSuggest);
            ImGui::PopStyleColor();
        }
        // Flash hint: when missed refreshes keep coming back, the first step that isn't done yet (the red
        // warnings above come first).
        if (!st.driftOn && st.flashHint && s.flashHints && s.enabled && !st.limitSuspect && st.layerOrder != 2)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, kAmber);
            // Not when video memory is tight: each buffer is a full-size image (about 33 MB at 4K).
            const bool vramTight = st.vramOver || (st.vramBudget > 0.0 && st.vramUse > st.vramBudget - 256.0);
            const bool fits4 = (s.frames == 2 || s.frames == 4) && st.realImages > 0 && st.realImages < 4 && !vramTight;
            // 1.0.57 (as DX): the GPU at its limit named, with its numbers; Queue one refresh ahead as Automatic or On
            const bool gpuBound = st.gpuStalls > 0 || st.gpuLoad >= 97.0;
            const bool qaNow = s.queueAhead == 1 || (s.queueAhead == 2 && st.qaAuto);
            char gpuWhy[160];
            if (st.gpuStalls > 0 && st.gpuLoad >= 0.0)
                snprintf(gpuWhy, sizeof(gpuWhy), "GPU %.0f %%, the presenter's refreshes waited behind the game's GPU work %d times in 10 s, up to %.0f ms",
                         st.gpuLoad, st.gpuStalls, st.gpuWaitMax);
            else if (st.gpuStalls > 0)
                snprintf(gpuWhy, sizeof(gpuWhy), "the presenter's refreshes waited behind the game's GPU work %d times in 10 s, up to %.0f ms",
                         st.gpuStalls, st.gpuWaitMax);
            else
                snprintf(gpuWhy, sizeof(gpuWhy), "the GPU is at %.0f %%", st.gpuLoad);
            if (fits4 && s.presBuffers == 4)
                ImGui::TextWrapped("4 presenter buffers apply when the swap chain is made again: press Ctrl+Shift+O, or "
                                   "restart the game.");
            else if (fits4)
            {
                if (gpuBound)
                    ImGui::TextWrapped("Flashes: the GPU is at its limit (%s). First try 4 presenter buffers: each refresh then waits "
                                       "on a buffer the GPU finished longer ago, and refreshes that show the same picture again need no "
                                       "drawing. No extra latency.", gpuWhy);
                else
                    ImGui::TextWrapped("Flashes? Try 4 presenter buffers: more slack for the strobe, and refreshes that show the same "
                                       "picture again need no drawing. No extra latency.");
                if (ImGui::SmallButton("Use 4 presenter buffers")) { s.presBuffers = 4; SaveKey("PresenterBuffers", "4"); }
                ImGui::SameLine();
            }
            else if (gpuBound && !qaNow && s.pacing)
            {
                ImGui::TextWrapped("Flashes: the GPU is at its limit (%s). Lower the game's settings or resolution until it stays below "
                                   "about 95 %%, or queue one refresh ahead: a finished refresh waits ready, so a late one doesn't flash "
                                   "(about %.0f ms more latency; Automatic adds it only while this keeps happening).",
                                   gpuWhy, st.refreshHz > 1.0 ? 1000.0 / st.refreshHz : 8.0);
                if (s.queueAhead != 2 && ImGui::SmallButton("Queue one refresh ahead: Automatic")) { s.queueAhead = 2; SaveKey("QueueAhead", "2"); }
                ImGui::SameLine();
                if (ImGui::SmallButton("Queue one refresh ahead: On")) { s.queueAhead = 1; SaveKey("QueueAhead", "1"); }
                ImGui::SameLine();
            }
            else if (gpuBound)
                ImGui::TextWrapped("Still flashing with a refresh queued ahead: the GPU is at its limit (%s). Lower the game's settings or "
                                   "resolution until it stays below about 95 %%, or use the Half refresh cap.", gpuWhy);
            else if (s.pacing && !qaNow)
            {
                ImGui::TextWrapped("Still flashing? Queue one refresh ahead keeps a finished refresh ready, so a late one doesn't "
                                   "flash. It adds one refresh of latency (about %.0f ms); Automatic adds it only while refreshes keep "
                                   "being missed.", st.refreshHz > 1.0 ? 1000.0 / st.refreshHz : 8.0);
                if (s.queueAhead != 2 && ImGui::SmallButton("Queue one refresh ahead: Automatic")) { s.queueAhead = 2; SaveKey("QueueAhead", "2"); }
                ImGui::SameLine();
                if (ImGui::SmallButton("Queue one refresh ahead: On")) { s.queueAhead = 1; SaveKey("QueueAhead", "1"); }
                ImGui::SameLine();
            }
            else
                ImGui::TextWrapped("Still flashing, and the presenter isn't waiting on the GPU: something else holds it up -- background "
                                   "programs, overlays, or the CPU at its limit. Close what isn't needed, or use the Half refresh cap.");
            ImGui::PopStyleColor(1);
            if (ImGui::SmallButton("Hide flash hints")) { s.flashHints = 0; SaveKey("FlashHints", "0"); }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("For this game. Advanced > Flash hints brings them back.");
        }
        else if (!s.flashHints && st.late > 0)
        {
            if (st.gpuStalls > 0)
                ImGui::TextColored(kAmber, "Missed refreshes break the strobe: the GPU is holding up the presenter's refreshes\n"
                                   "(%d times in 10 s, up to %.0f ms). Lower the game's settings, or queue one refresh ahead.", st.gpuStalls, st.gpuWaitMax);
            else
                ImGui::TextColored(kAmber, "Missed refreshes break the strobe: check VRR is off and nothing caps the presenter.");
        }
        if (st.hitchPaused)
            ImGui::TextColored(kAmber, "Hitch guard: BFI paused (loading or missed refreshes)");
        if (st.unevenRep + st.unevenSkip >= 3)
        {
            // The cap in effect: one game frame per strobe cycle while the automatic frame cap is down (it warned
            // "below 120" at 60 fps, the rate the automatic cap had chosen).
            const bool autoDown = s.gameCap == 1 && s.autoCap && st.autoCapDown && !st.autoCapProbe;
            // 1.0.74 t16: at the frame rate cap, the rate in use (the automatic one's, not the slider's: it warned "30 of 60 fps"
            // with the automatic cap at 30); with Automatic only at its lowest rate (above it the cap steps down by itself)
            const bool fpsCapUi = s.gameCap == 6, autoUi = fpsCapUi && st.autoFps > 0.0f;
            const double strobeUi = st.refreshHz / std::max(1, s.frames);
            const bool autoLowest = autoUi && st.autoFps <= std::max(20.0, 0.5 * strobeUi) + 0.5;
            const double capRate = autoDown ? st.refreshHz / std::max(1, s.frames)
                                 : fpsCapUi ? (autoUi ? (double)st.autoFps : (double)s.capFps)
                                 : st.refreshHz / std::max(1, CapPeriod(s.gameCap, s.frames, s.capDivisor));
            char gp[48] = "";
            if (st.gpuLoad >= 0.0) snprintf(gp, sizeof(gp), " (GPU %.0f %%)", st.gpuLoad);
            if (s.gameCap >= 1 && st.gameFps < 0.97 * capRate && (!autoUi || autoLowest))
                ImGui::TextColored(kAmber, "The game is below the cap's frame rate (%.0f of %.0f fps%s): motion stutters.\n"
                                   "Lower its settings or resolution, or use a lower cap (Half refresh).", st.gameFps, capRate, gp);
            else if (!fpsCapUi)   // t16: at the frame rate cap a flash without a new frame is expected (frame warp fills it)
                ImGui::TextColored(kAmber, "%s", st.fgActive && s.pacingMode == 1
                    ? "Game frames reach the strobe unevenly: frame generation is handing frames over in bunches,\n"
                      "and Lowest latency shows only the newest of each. Use Smooth pacing (every frame once, in order)."
                    : st.gpuLoad >= 0.0 && st.gpuLoad < 90.0
                    ? "Game frames reach the strobe unevenly: motion may stutter. The GPU has room, so the game is\n"
                      "finishing frames right at the refresh on its own clock -- try Smooth pacing or the Half refresh cap."
                    : "Game frames reach the strobe unevenly: motion may stutter. If it persists, the GPU\n"
                      "is probably finishing frames right at the refresh -- lower settings or try Smooth pacing.");
        }
    }
        ImGui::EndChild();
    }

    // ================================================================ 1. strobe
    if (ImGui::CollapsingHeader("Strobe", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Combo("Method (Ctrl+Shift+M)", &s.method, "BFI (black frames + highlight roll-off)\0Variable MPRT (brightness budget)\0");
        ImGui::SliderInt("Frames per cycle", &s.frames, 2, 8);
        ImGui::SliderFloat("Gain vs blur", &s.gain, 0.3f, 1.0f, "%.2f");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("0.5 = lit frame unchanged (half average brightness).\n1.0 = full brightness: BFI rolls off highlights, MPRT spills them into the dark frame.");
        ImGui::SliderFloat("Dark frame floor", &s.dfloor, 0.0f, 0.5f, "%.2f");
        if (s.method == 0)
        {
            bool ro = s.rolloff != 0;
            if (ImGui::Checkbox("Highlight roll-off", &ro)) s.rolloff = ro ? 1 : 0;
            if (s.rolloff) ImGui::SliderFloat("Roll-off knee", &s.knee, 0.5f, 0.95f, "%.2f");
        }
        bool sine = s.sine != 0, inv = s.invert != 0;
        if (ImGui::Checkbox("Sine BFI", &sine)) s.sine = sine ? 1 : 0;
        ImGui::SameLine();
        if (ImGui::Checkbox("Invert cycle (frames > 2)", &inv)) s.invert = inv ? 1 : 0;
        bool lcd = s.lcdSwap != 0;
        if (ImGui::Checkbox("LCD: prevent image retention (phase swap)", &lcd)) s.lcdSwap = lcd ? 1 : 0;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("For LCD monitors (IPS, VA, TN) -- not needed on OLED.\n"
                                                      "An LCD drives each refresh with the opposite voltage of the one before. With an even\n"
                                                      "number of frames per cycle every lit refresh gets the same voltage, and the panel can\n"
                                                      "keep a ghost of the image (temporary image retention). Every N seconds this fades the\n"
                                                      "strobe to a steady picture for about half a second, shifts it by one refresh and fades\n"
                                                      "it back, so the lit refreshes alternate between the two voltages. No flicker; motion is\n"
                                                      "briefly a little softer.");
        if (s.lcdSwap)
        {
            ImGui::Indent(16.0f);
            const char *modes[] = { "Immediate: fade, shift, fade back", "Gradual: the lit window drifts slowly" };
            int md = s.lcdGradual ? 1 : 0;
            ImGui::SetNextItemWidth(OverlayTextWidth(modes[1]) + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f);
            if (ImGui::Combo("Mode", &md, modes, 2)) s.lcdGradual = md;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Immediate: every N seconds the strobe fades to a steady picture, shifts by one refresh and\n"
                                                          "fades back. Best at 2 frames per cycle (e.g. 120 Hz).\n"
                                                          "Gradual: the lit window drifts later by a tiny fraction of a refresh every refresh, so it\n"
                                                          "visits every refresh of the cycle once per period, with no fade and no stutter. At 4 or\n"
                                                          "more frames per cycle (e.g. 240 Hz and up) it drifts continuously. At 2 frames it holds\n"
                                                          "sharp on one refresh, then drifts to the other over a few seconds and holds again, since\n"
                                                          "mid-drift motion is softer. Plain strobe only: with Sine BFI, Invert cycle or Rolling scan,\n"
                                                          "Immediate is used.\n"
                                                          "Design after the Blur Busters CRT beam simulator's LCD Saver.");
            if (s.lcdGradual)
            {
                if (s.frames == 2)
                {
                    ImGui::SliderInt("Hold seconds (0 = drift continuously)", &s.lcdHoldSec, 0, 600);
                    if (s.lcdHoldSec > 0) ImGui::SliderInt("Drift seconds", &s.lcdDriftSec, 2, 60);
                    else ImGui::SliderInt("Seconds per full drift", &s.lcdGradSec, 20, 1200);
                    ImGui::TextDisabled("2 frames per cycle: holds sharp, drifts briefly to the other refresh, holds again.");
                }
                else ImGui::SliderInt("Seconds per full drift", &s.lcdGradSec, 20, 1200);
                if (s.sine || s.invert || s.rolling) ImGui::TextDisabled("Sine BFI / Invert cycle / Rolling scan on: Immediate is used.");
            }
            else ImGui::SliderInt("Seconds between phase swaps", &s.lcdSwapSec, 1, 300);
            if (s.frames % 2) ImGui::TextDisabled("Odd frames per cycle: the lit refresh already alternates, nothing to do.");
            ImGui::Unindent(16.0f);
        }

        bool rsc = s.rolling != 0;
        if (ImGui::Checkbox("Rolling scan (Ctrl+Shift+S)", &rsc)) s.rolling = rsc ? 1 : 0;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("One horizontal band per sub-frame, lit in turn from the top down, like a CRT beam.\n"
                                                      "The screen as a whole never goes dark: less visible flicker. Fast pans can show\n"
                                                      "a step at the seam -- use phosphor decay to hide it.");
        if (s.rolling)
        {
            ImGui::Indent(16.0f);
            ImGui::SliderFloat("Phosphor decay (sub-frames, 0 = off)", &s.rollDecay, 0.0f, 1.0f, "%.2f");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Each row lights when the simulated beam passes it and fades out over this long,\n"
                                                          "like CRT phosphor (Blur Busters CRT simulator style). No seam: the band edge\n"
                                                          "moves with the beam and fades instead of switching. Longer = smoother and less\n"
                                                          "flicker, but more blur. 0.2-0.4 is a good start; 0 = hard bands with a seam.");
            if (s.rollDecay <= 0.0f)
                ImGui::SliderFloat("Seam softness (share of screen height)", &s.rollSeam, 0.0f, 0.3f, "%.2f");
            if (s.rollDecay <= 0.0f && ImGui::IsItemHovered()) ImGui::SetTooltip("Blended zone where two bands meet. Pixels in it share their light between both\n"
                                                                  "sub-frames, so they are lit longer: visible blur along the seam in motion.\n"
                                                                  "0 = hard edge, no blur. Phosphor decay (above) hides the edge without a seam.");
            ImGui::Unindent(16.0f);
        }
        bool spc = s.split != 0;
        if (ImGui::Checkbox("Split comparison (Ctrl+Shift+C)", &spc)) s.split = spc ? 1 : 0;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("One side of the screen without BFI, the other with it, at the same brightness:\n"
                                                      "shows what BFI does to motion in one picture (for videos and comparisons).\n"
                                                      "Idea: unrefined803.");
        if (s.split)
        {
            ImGui::Indent(16.0f);
            int side = s.splitSide;
            ImGui::Combo("Without BFI", &side, "Left side\0Right side\0");
            s.splitSide = side ? 1 : 0;
            ImGui::SliderInt("Seam position (% of width)", &s.splitPos, 5, 95);
            ImGui::SliderInt("Seam softness (pixels, 0 = hard)", &s.splitSeam, 0, 400);
            ImGui::Unindent(16.0f);
        }
        bool osd = s.osd != 0;
        if (ImGui::Checkbox("On-screen display (Ctrl+Shift+F)", &osd)) s.osd = osd ? 1 : 0;
        if (s.osd) { ImGui::SameLine(); if (ImGui::SmallButton("Reset totals (Ctrl+Shift+Z)")) Osd::ResetTotals(Now()); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("A small panel over the game: its frame rate and frame time, the presenter's lost and repeated\n"
                                                      "frames and missed refreshes, a frame-time graph and CPU / GPU load (GPU: NVIDIA).\n"
                                                      "For changing the game's settings without RTSS or opening this menu.");
        if (s.osd)
        {
            ImGui::Indent(16.0f);
            ImGui::Combo("Corner", &s.osdCorner, "Top left\0Top right\0Bottom left\0Bottom right\0");
            bool og = s.osdGraph != 0, ol = s.osdLoads != 0;
            if (ImGui::Checkbox("Frame-time graph", &og)) s.osdGraph = og ? 1 : 0;
            ImGui::SameLine();
            if (ImGui::Checkbox("CPU / GPU load", &ol)) s.osdLoads = ol ? 1 : 0;
            ImGui::SliderFloat("Size", &s.osdScale, 0.75f, 2.5f, "%.2f");
            ImGui::Unindent(16.0f);
        }
    }

    // ================================================================ 2. brightness and output
    if (ImGui::CollapsingHeader("Brightness and output", ImGuiTreeNodeFlags_DefaultOpen))
    {
        int out = s.output + 1;
        if (ImGui::Combo("Output", &out, kOutputNames)) s.output = out - 1;
        ImGui::SliderFloat("Display peak (nits)", &s.peakNits, 50.0f, 4000.0f, "%.0f");
        if (s.peakNits < 100.0f)
        {
            // below 100 only on purpose: say what it does, in red
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.35f, 0.3f, 1.0f));
            ImGui::TextWrapped("Below 100 nits: the lit refresh can't reach SDR white (80 nits or more), so the picture is darker "
                               "than with BFI off and highlights are flattened to this ceiling. Only for a dim display or a "
                               "deliberately dim picture.");
            ImGui::PopStyleColor();
        }
        bool ag = s.ablGuard != 0;
        if (ImGui::Checkbox("ABL guard (keep bright scenes within the panel's budget)", &ag)) s.ablGuard = ag ? 1 : 0;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("OLED panels dim the picture when a refresh puts out too much light overall (area x brightness).\nWith BFI the lit refresh carries the boost, so bright skies and white screens can trigger it.\nThe lit-refresh ceiling is lowered just enough to stay within the budget. HDR only.");
        if (s.ablGuard)
        {
            ImGui::Indent(16.0f);
            ImGui::SliderInt("Panel budget (average nits of a lit refresh)", &s.ablBudget, 50, 1500);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Your panel's full-screen (100%% window) white brightness. Bright areas are held to what the\npanel sustains at their size: from Peak brightness at 10%% of the screen down to this budget at\n100%% (AblCurve in the ini takes your panel's measured curve). The ceiling is lowered just enough;\nsmall highlights keep the full one. Lower it if bright scenes still darken.");
            if (s.ablBudget < 100)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.35f, 0.3f, 1.0f));
                ImGui::TextWrapped("Below 100 nits: bright scenes are cut hard, so the brightness swings between dark and "
                                   "bright scenes get larger. Only if your panel really holds this little on a full white screen.");
                ImGui::PopStyleColor();
            }
            bool acol = s.ablColor != 0;
            if (ImGui::Checkbox("Count colours by their brightest channel", &acol)) s.ablColor = acol ? 1 : 0;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("A saturated red or blue costs an OLED more power per nit than white, so a large coloured area\n"
                                                          "can trigger the panel's dimming sooner than its brightness suggests. On: each area counts by its\n"
                                                          "brightest colour channel (never less than its brightness) -- the ceiling is lowered sooner in such\n"
                                                          "scenes, never later. Off: by brightness only (before 1.0.62).");
            if (st.litAvg >= 0.0)
                ImGui::Text("Scene asks for: %.0f nits average   After ceiling: %.0f   Ceiling in use: %.0f nits", st.rawAvg, st.litAvg, st.ceilInUse);
            ImGui::Unindent(16.0f);
        }
        bool sh = s.sdrToHdr != 0;
        if (ImGui::Checkbox("SDR games: present as HDR10 (applies when the swap chain is next created)", &sh)) s.sdrToHdr = sh ? 1 : 0;
#ifdef _WIN32
        if (GetModuleHandleA("AutoHDR.addon64") || GetModuleHandleA("AutoHDR.addon32") || GetModuleHandleA("AutoHDR.addon"))
            ImGui::TextWrapped("AutoHDR add-on loaded: it upgrades the game's swap chain to HDR and its effect (e.g. "
                               "AdvancedAutoHDR.fx) does the conversion; BFI Presenter's SDR to HDR then stays off. Use one or the other.");
#endif
        if (s.sdrToHdr)
        {
            ImGui::Indent(16.0f);
            ImGui::SliderFloat("SDR white (nits)", &s.sdrWhite, 80.0f, 600.0f, "%.0f");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Windows: 80 + 4 x the 'SDR content brightness' slider (40 -> 240).");
            ImGui::SliderFloat("SDR highlights expand to (nits, 0 = off)", &s.sdrHiNits, 0.0f, 2000.0f, "%.0f");
            if (s.sdrMethod != 2) ImGui::SliderFloat("Highlight expansion starts at (SDR signal)", &s.sdrKnee, 0.3f, 0.95f, "%.2f");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Below this level the image is unchanged; above it the brightest parts\nstretch toward the highlight value (an HDR look for SDR games).");
            ImGui::Combo("Highlights stretched by", &s.sdrMethod, "Brightest channel\0Luminance (mostly near-white highlights)\0RenoFX HDR Boost (ShortFuse)\0");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Brightest channel also brightens bright saturated colours (reds, blues).\nLuminance stretches mostly near-white highlights; saturated colours stay closer to SDR.");
            if (s.sdrMethod == 2)
            {
                ImGui::TextDisabled("RenoFX HDR Boost (ShortFuse, MIT): boost = highlights / SDR white (e.g. 2.5x).");
                ImGui::SliderFloat("Boost start (linear, 1 = SDR white)", &s.sdrBoostStart, 0.001f, 0.99f, "%.3f");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Where the boost begins: lower affects more of the image, higher only the brightest parts.");
                ImGui::SliderFloat("Ramp intensity", &s.sdrBoostRamp, 0.25f, 4.0f, "%.2f");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Shape of the smooth rise from the start to the peak.");
                ImGui::Combo("Boost working space", &s.sdrBoostSpace, "LMS (RenoFX default, hue restored)\0Brightness (Yf, colour balance kept)\0");
                ImGui::SliderFloat("Boost colour (0-100)", &s.sdrBoostColor, 0.0f, 100.0f, "%.0f");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("How much colour expansion the boost adds while keeping its brightness:\n0 = the source colour balance, 100 = the full result of the working space.");
                bool apl = s.sdrBoostApl != 0;
                if (ImGui::Checkbox("APL limiter", &apl)) s.sdrBoostApl = apl ? 1 : 0;
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("RenoFX's APL Limiter: lowers the boost in bright scenes. Above an average picture level of 30%%\nof SDR white it fades out smoothly, and an all-white screen gets no boost.");
                if (s.sdrBoostApl && st.aplNow >= 0.0)
                {
                    ImGui::SameLine();
                    ImGui::TextDisabled("scene average %.0f%%, boost %.0f%%", st.aplNow * 100.0, (1.0 - st.aplCut) * 100.0);
                }
            }
            ImGui::Combo("SDR decoding", &s.sdrGamma, "sRGB curve (as Windows)\0Gamma 2.2 (deeper shadows)\0Gamma 2.4 (dark-room grading)\0");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("How the SDR picture is turned into light. Most SDR games were made on gamma 2.2 screens:\nthe sRGB curve (Windows' own SDR-in-HDR and Auto HDR) shows their shadows a little raised.");
            ImGui::SliderFloat("Gamut expansion", &s.sdrGamut, 0.0f, 1.0f, "%.2f");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Moves bright saturated colours past SDR's colour range, toward the wider colours of\nHDR games (after Pumbo's AdvancedAutoHDR / Unreal Engine). 0 = SDR's colours exactly.");
            ImGui::Unindent(16.0f);
        }
    }

    // ================================================================ 3. frame pacing and latency
    // Grouped by the cap, as in the DX add-on: the cap first, then what applies at the Refresh rate cap, then below it,
    // then every cap. Options that don't apply to the cap in use are greyed out with the reason.
    if (ImGui::CollapsingHeader("Frame pacing and latency", ImGuiTreeNodeFlags_DefaultOpen))
    {
        const int per = CapPeriod(s.gameCap, s.frames, s.capDivisor);
        {
            static const char *kCapNames[] = { "no cap", "Refresh rate", "Half refresh", "Quarter refresh", "one game frame per strobe cycle", "Custom cap", "frame rate cap" };
            char use[320];
            int n = 0;
            if (s.gameCap == 1 && s.autoCap)
            {
                if (st.fgActive)             n = snprintf(use, sizeof(use), "Refresh rate (frame generation)");
                else if (st.autoCapProbe)    n = snprintf(use, sizeof(use), "automatic cap: trying Refresh rate");
                else if (st.autoCapDown && st.rfxLimitUs > 0) n = snprintf(use, sizeof(use), "automatic cap: one presented frame per strobe cycle (Reflex frame limit)");
                else if (st.autoCapDown && st.fsState == 3)   n = snprintf(use, sizeof(use), "automatic cap: one game frame per strobe cycle, released %.1f ms before the flash", st.fsLeadMs);
                else if (st.autoCapDown)     n = snprintf(use, sizeof(use), "automatic cap: one game frame per strobe cycle");
                else                         n = snprintf(use, sizeof(use), "Refresh rate (automatic cap ready)");
            }
            else if (s.gameCap == 6) n = snprintf(use, sizeof(use), "frame rate cap, %.0f fps%s, held after the game's present", st.autoFps > 0.0f ? (double)st.autoFps : (double)s.capFps, st.autoFps > 0.0f ? " (automatic)" : "");
            else n = snprintf(use, sizeof(use), "%s", kCapNames[(s.gameCap >= 0 && s.gameCap <= 5) ? s.gameCap : 0]);
            if (n > 0 && n < (int)sizeof(use))
                snprintf(use + n, sizeof(use) - n, ", %s pacing, %d frame%s ahead", s.pacingMode == 1 ? "lowest latency" : "smooth",
                         st.aheadInUse, st.aheadInUse == 1 ? "" : "s");
            // The game stays below the cap in use for 5 s: something outside the presenter limits it.
            double capFps = 0.0;
            if (st.refreshHz > 1.0 && !st.fgActive && !st.hitchPaused && !st.autoCapProbe)
            {
                if (s.gameCap == 1 && s.autoCap && st.autoCapDown) capFps = st.refreshHz / std::max(1, s.frames);
                else if (per >= 2) capFps = st.refreshHz / per;
                else if (s.gameCap == 6 && st.autoFps > 0.0f) capFps = st.autoFps <= std::max(20.0, 0.5 * st.refreshHz / std::max(1, s.frames)) + 0.5 ? st.autoFps : 0.0;   // t16: Automatic: only at its lowest rate
                else if (s.gameCap == 6) capFps = s.capFps;
            }
            static double belowT = -1.0;
            const double tNow = Now();
            const bool below = capFps > 0.0 && st.gameFps > 1.0 && st.gameFps < 0.9 * capFps;
            if (!below) belowT = -1.0; else if (belowT < 0.0) belowT = tNow;
            if (below && tNow - belowT >= 5.0)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, kAmber);
                ImGui::TextWrapped("In use: %s", use);
                ImGui::TextWrapped("The game runs at %.0f fps, below the %.0f fps cap: something outside BFI Presenter limits it "
                                   "(its graphics settings, its own fps limit, video memory). Lower the game's settings, or choose "
                                   "a lower cap (e.g. Quarter refresh for a steady 30 fps at 120 Hz).", st.gameFps, capFps);
                ImGui::PopStyleColor(1);
            }
            else ImGui::TextWrapped("In use: %s", use);
        }
        ImGui::Combo("Game frame cap", &s.gameCap, "Off\0Refresh rate\0Half refresh (one game frame per lit + dark pair)\0Quarter refresh (one game frame per two lit + dark pairs)\0One game frame per strobe cycle (refresh / Frames)\0Custom (refresh / divisor)\0Frame rate (any fps, for frame warp's Even pacing)\0");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Refresh rate: lowest latency when the game holds it; with the automatic frame cap below it also\nsteps down to one game frame per strobe cycle when the game can't (the usual choice).\nHalf refresh = 60 fps at 120 Hz: every game frame is shown once lit, the smoothest motion\nwith 2-frame BFI. With frame generation use Refresh rate: Half throws away half the generated frames.\nOne game frame per strobe cycle: refresh / Frames per cycle -- 60 fps at 360 Hz with 6 frames,\n90 fps at 360 Hz with 4, 80 fps at 240 Hz with 3.\nCustom: the game gets a new frame every N refreshes.");
        if (s.gameCap == 5)
        {
            ImGui::Indent(16.0f);
            ImGui::SliderInt("Refreshes per game frame", &s.capDivisor, 1, 8);
            ImGui::Unindent(16.0f);
        }
        if (s.gameCap == 6)
        {
            ImGui::Indent(16.0f);
            ImGui::SliderFloat("Frame rate", &s.capFps, 20.0f, 240.0f, "%.0f fps");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("The game held to this frame rate after each of its presents, like a frame limiter (e.g. 45 or\n"
                                  "50 fps, between the 40 and 60 the other caps give at 120 Hz). It isn't in step with the flashes,\n"
                                  "so a new frame comes on some flashes and not others: use frame warp with Even pacing, which\n"
                                  "places every flash in time. No just-in-time release. CapFps.");
            {
                bool au = s.capFpsAuto != 0;
                if (ImGui::Checkbox("Automatic: the highest rate the game holds now", &au)) s.capFpsAuto = au ? 1 : 0;
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("The rate is picked from simple fractions of the strobe rate (30, 40, 45, 48 or 60 fps at a 60 Hz\n"
                                      "strobe), so the flashes keep a steady pattern. It steps down at once when the game falls short and\n"
                                      "steps up only after 15 s with room for the next rate; a step up that fails isn't tried again for a\n"
                                      "while. The rate above is the highest it goes, and where it starts (raise it to e.g. 60 for games that sometimes\n"
                                      "hold the strobe rate). Use it with frame warp's Even pacing. For games whose frame rate varies by area;\n"
                                      "a game that holds close to 60 is better at Refresh rate with frame warp filling. CapFpsAuto.");
                if (s.capFpsAuto && st.autoFps > 0.0f) { ImGui::SameLine(); ImGui::TextDisabled("(now %.0f fps)", (double)st.autoFps); }
                // t17: a rate set above the strobe rate -- Automatic never goes above it; a fixed rate above it makes frames
                // that are never shown (e.g. 180 fps with a 120 Hz strobe at 240 Hz, 2 frames per cycle)
                {
                    const double strobeUi = st.refreshHz > 1.0 ? st.refreshHz / std::max(1, s.frames) : 0.0;
                    if (strobeUi > 1.0 && s.capFps > strobeUi + 0.5)
                    {
                        if (s.capFpsAuto)
                            ImGui::TextDisabled("The rate set (%.0f fps) is above the strobe rate (%.0f Hz): Automatic goes up to %.0f fps.",
                                                (double)s.capFps, strobeUi, strobeUi);
                        else
                            ImGui::TextColored(kAmber, "The rate set (%.0f fps) is above the strobe rate (%.0f Hz): frames beyond %.0f a second are\n"
                                               "never shown -- set %.0f fps or lower (or Refresh rate).", (double)s.capFps, strobeUi, strobeUi, strobeUi);
                    }
                }
            }
            if (!s.frameWarp || !s.warpEven)
                ImGui::TextColored(kAmber, "Without frame warp's Even pacing the flashes with no new frame fall unevenly: motion stutters.");
            ImGui::Unindent(16.0f);
        }
        if (per >= 1)
        {
            const double hz = st.refreshHz > 1.0 ? st.refreshHz : 0.0;
            if (hz > 0.0) ImGui::TextDisabled("Cap: %.0f fps (a new game frame every %d refresh%s)", hz / per, per, per == 1 ? "" : "es");
            if (per >= 2 && per % s.frames != 0)
                ImGui::TextColored(kAmber, "%d refreshes per game frame doesn't fit %d frames per cycle: some game frames start\n"
                                   "on a dark refresh and motion judders. Use a multiple of %d.", per, s.frames, s.frames);
        }

        // ---------------------------------------------------------- at the Refresh rate cap
        ImGui::Spacing();
        ImGui::SeparatorText("At the Refresh rate cap");
        ImGui::BeginDisabled(s.gameCap != 1);
        {
            bool ac = s.autoCap != 0;
            if (ImGui::Checkbox("Automatic frame cap", &ac)) s.autoCap = ac ? 1 : 0;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("While the game can't hold the refresh rate, the cap drops to one game frame per strobe cycle\n"
                                                          "(e.g. 60 fps at 120 Hz with 2 frames), so every flash shows the next frame instead of frames\n"
                                                          "dropped unevenly (judder). Back to Refresh rate after a short try that holds the refresh rate.\n"
                                                          "With frame generation only in games with NVIDIA Reflex, and only at 2x where it leaves about\n"
                                                          "30 rendered fps (applied at the game's Reflex sleep); otherwise frame generation stays at Refresh.");
            if (s.autoCap && s.gameCap == 1)
            {
                ImGui::SameLine();
                if (st.rfxLimitUs > 0) ImGui::TextDisabled("(in use: one presented frame per strobe cycle, Reflex frame limit %.1f ms)", st.rfxLimitUs / 1000.0);
                else ImGui::TextDisabled("%s", st.fgActive ? "(Refresh rate: frame generation)" : st.autoCapProbe ? "(trying Refresh rate)" :
                                               st.autoCapDown ? "(in use: one game frame per strobe cycle)" : "(at Refresh rate)");
            }
            ImGui::Indent(16.0f);
            ImGui::BeginDisabled(!s.autoCap);
            bool fs = s.autoCapFrameStart != 0;
            ImGui::BeginDisabled(st.fgActive);   // frame generation stays at Refresh or uses Reflex's frame limit
            if (ImGui::Checkbox("Time the frame start", &fs)) s.autoCapFrameStart = fs ? 1 : 0;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("While the automatic frame cap holds one game frame per strobe cycle: start times across the\n"
                                                          "strobe cycle are tried (about 24 s) and the one with every frame shown and the shortest\n"
                                                          "time from release to flash is kept, so finished frames don't wait for their flash. Not used\n"
                                                          "where frames are already ready just before the flash, or in games that time their frames\n"
                                                          "themselves (emulators). Needs Lowest latency pacing.");
            if (s.autoCap && s.autoCapFrameStart && s.gameCap == 1 && st.autoCapDown && !st.autoCapProbe && !st.fgActive)
            {
                char fsTxt[96] = "";
                if (st.fsState == 1) snprintf(fsTxt, sizeof(fsTxt), "(checking)");
                else if (st.fsState == 2) snprintf(fsTxt, sizeof(fsTxt), "(trying start times)");
                else if (st.fsState == 3) snprintf(fsTxt, sizeof(fsTxt), "(in use: released %.1f ms before the flash)", st.fsLeadMs);
                else if (st.fsState == 4) snprintf(fsTxt, sizeof(fsTxt), "(not needed: left at the usual release -- the log says why)");
                else if (st.fsState == 5) snprintf(fsTxt, sizeof(fsTxt), "(not used: the game runs a little slower than the strobe -- see the log)");
                if (fsTxt[0]) { ImGui::SameLine(); ImGui::TextDisabled("%s", fsTxt); }
            }
            ImGui::EndDisabled();
            if (st.fgActive) { ImGui::SameLine(); ImGui::TextDisabled(st.rfxLimitUs > 0 ? "(not used: Reflex's frame limit paces frame generation)" :
                                                                      "(not used with frame generation)"); }
            else if (s.autoCap && s.autoCapFrameStart && s.pacingMode != 1) { ImGui::SameLine(); ImGui::TextColored(kAmber, "needs Lowest latency pacing"); }
            bool lp = s.learnPerGame != 0;
            ImGui::BeginDisabled(st.fgActive);   // with frame generation the cap isn't learned (Refresh, or Reflex's frame limit)
            if (ImGui::Checkbox("Remember per game", &lp)) s.learnPerGame = lp ? 1 : 0;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("What the automatic frame cap finds for a game (one game frame per strobe cycle, the frame\n"
                                                          "start time) is kept in BFIPresenter_learned.ini, and the next session starts from it instead\n"
                                                          "of finding it again. Each game of an emulator is kept apart (by its window title). Still\n"
                                                          "checked as usual: tries at Refresh rate, a new search after lost frames. Once you've settled\n"
                                                          "on a game's settings, press Forget this game once.");
            if (s.learnPerGame)
            {
                ImGui::SameLine();
                if (ImGui::SmallButton("Forget this game")) { g_learnForgetFile.store(true); g_learnForgetNow.store(true); }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Deletes what was remembered for this game and starts over now: the cap goes back to\n"
                                                              "Refresh rate and steps down again if needed, and the frame start is searched for again.\n"
                                                              "E.g. after changing the game's graphics settings or the display mode.");
            }
            ImGui::EndDisabled();
            if (st.fgActive) { ImGui::SameLine(); ImGui::TextDisabled("(not used with frame generation)"); }
            ImGui::EndDisabled();
            ImGui::Unindent(16.0f);
        }
        ImGui::EndDisabled();
        if (s.gameCap != 1) ImGui::TextDisabled("Only with the Refresh rate cap.");

        // ---------------------------------------------------------- below the refresh rate
        ImGui::Spacing();
        ImGui::SeparatorText("At caps below the refresh rate");
        ImGui::BeginDisabled(per < 2);
        {
            bool cj = s.capJit != 0;
            if (ImGui::Checkbox("Just-in-time release", &cj)) s.capJit = cj ? 1 : 0;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Releases the game for each frame at the lit refresh minus its measured frame time and a\n"
                                                          "margin, so every frame lands on the same lit refresh: no repeat-then-skip at Half, no\n"
                                                          "1-then-3 cycle frames at Quarter. Light games also get fresher frames. On by default.");
            if (s.capJit && per >= 2)
            {
                static const char *kLrNames[] = { "off (needs Wait for vblank)", "measuring", "active", "at its limit (frames finish too close to the refresh)" };
                ImGui::Indent(16.0f);
                ImGui::TextDisabled("%s", kLrNames[st.lrState & 3]);
                if (st.lrState >= 2)
                    ImGui::TextDisabled("Frames take %.1f ms, margin %.1f ms: released %.1f ms before the refresh (misses last second: %d)",
                                        st.lrEst, st.lrMargin, st.lrEst + st.lrMargin, st.lrMisses);
                ImGui::Unindent(16.0f);
            }
        }
        ImGui::EndDisabled();
        if (per < 2) ImGui::TextDisabled("Only with Half, Quarter, one game frame per strobe cycle or Custom.");

        // ---------------------------------------------------------- every cap
        ImGui::Spacing();
        ImGui::SeparatorText("Every cap");
        bool fw = s.frameWarp != 0;
        if (ImGui::Checkbox("Frame warp: fill missing frames (Ctrl+Shift+W)", &fw)) s.frameWarp = fw ? 1 : 0;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("For games just under the strobe rate (50-59 fps against a 60 Hz strobe), and with Even pacing\n"
                                                      "for a steady lower rate held by the frame rate cap (e.g. 40 or 45 fps, or Automatic). A strobe\n"
                                                      "cycle without a new game frame normally lights the last one again: the picture stands\n"
                                                      "still for a flash, then jumps. Frame warp shows that frame moved part of the way along the\n"
                                                      "camera's motion instead. Frames that arrive in time are shown exactly as rendered, and no\n"
                                                      "frame is held back, so it adds no latency (unlike frame generation).\n"
                                                      "\n"
                                                      "Worth trying: a game that holds about 75-99%% of the strobe rate and misses a frame now and\n"
                                                      "then, in camera pans and turns.\n"
                                                      "Not useful: the game holds the strobe rate (nothing to fill); far below it (use the Half\n"
                                                      "cap or frame generation); for hitches and loading stalls; for things that move on their own\n"
                                                      "(a character, a car), which keep their stutter. With frame generation it works, with less to fill.\n"
                                                      "A filled flash is a guess: edges of things moving against the background can smear for that\n"
                                                      "flash, and a CRT shader's mask moves with the picture. Details: the settings guide.");
        {
            bool ch = s.crtHandoff != 0;
            if (ImGui::Checkbox("Apply CRT-Standalone after frame warp", &ch)) s.crtHandoff = ch ? 1 : 0;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("CRT-Standalone's mask, scanlines, halation and glow -- and its passes after them: sharpen,\n"
                                                          "scanline soften, grain, noise floor, gamut expand, corner round -- are drawn by the presenter\n"
                                                          "after frame warp, so a moved frame doesn't move them with the picture (moire, mostly in the\n"
                                                          "sky). Needs BFI_PRESENTER_HANDOFF=1 in CRT-Standalone's preprocessor definitions too: its\n"
                                                          "settings stay in its own window. Not with its ENABLE_SCANLINE_SS=1, nor without the\n"
                                                          "realtime compute queue (64-bit only) yet. HDR games: CRT-Standalone's PIPELINE 2 (HDR10) or 1 (scRGB) draws the pattern\n"
                                                          "more accurately than PIPELINE 0, at the cost of some GPU time (lower fps). Turned on while the game runs, the swap\n"
                                                          "chain is rebuilt once for it (a short pause). Costs GPU time (the CRT picture for every flash with a new picture) and about 230 MB\n"
                                                          "of video memory at 4K: only turn it on in a game where the moire is visible.");
            if (s.crtHandoff)
            {
                const int cs = crtvk::state.load();
                ImGui::SameLine();
                ImGui::TextDisabled(cs == 2 && g_crtReady.load() == 2 ? "(off: the presenter has no compute queue in this game -- see the log)" :
                                    cs == 2 && !g_crtReady.load() ? "(the swap chain is rebuilt for it: Ctrl+Shift+O if the pattern doesn't show)" : cs == 2 ? "(in use)" : cs == 1 ? "(CRT-Standalone doesn't hand off)" : cs == -1 ? "(not with this CRT-Standalone setup)" : cs == -3 ? "(CRT-Standalone's PIPELINE doesn't match this game's frames: see the log)" :
                                    cs == -2 ? "(off: see BFIPresenterVK.log)" : "(waiting)");
            }
        }
        if (s.frameWarp)
        {
            ImGui::Indent(16.0f);
            if (st.warpOn < 0) ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f), "Frame warp is not available (see BFIPresenterVK.log).");
            else if (st.warpOn == 2) ImGui::Text("At work: game at %.0f%% of the strobe rate, %d cycles a second moved (%.2f frames ahead on average).",
                                                 st.warpRate * 100.0, st.warpCycles, st.warpAvg);
            else if (st.ipNow > 0) ImGui::Text("At work: frame interpolation, game at %.0f%% of the strobe rate, %d cycles a second drawn between frames.", st.warpRate * 100.0, st.ipBetween);
            else if (st.ipCan && st.warpRate > 0.0) ImGui::Text("Ready: frame interpolation, game at %.0f%% of the strobe rate.", st.warpRate * 100.0);
            else if (st.warpRate > 0.0) ImGui::Text("Waiting: game at %.0f%% of the strobe rate.", st.warpRate * 100.0);
            else ImGui::Text("Waiting for the game's frame rate.");
            bool gm = s.warpGame != 0;
            if (ImGui::Checkbox("Use the game's own motion vectors and depth", &gm)) s.warpGame = gm ? 1 : 0;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Where the game hands DLSS (Vulkan, 64-bit) its motion vectors and depth, frame warp\n"
                                                          "moves each part of the picture by the game's own motion for it, and where things overlap\n"
                                                          "the nearer one stays in front -- instead of the motion it measures from the picture,\n"
                                                          "which can only follow the camera. The line below says which one is in use.");
            {
                const int src = st.warpCycles ? st.warpSrc : (s.warpGame ? st.warpGameState : 0);
                ImGui::Text("Motion used: %s", src == 1 ? "the game's motion vectors and depth, from DLSS" : src == 2 ? "the game's motion vectors (no depth), from DLSS"
                                                   : "measured from the picture");
                if (s.warpGame && st.warpGameState == 0 && ImGui::IsItemHovered())
                    ImGui::SetTooltip("This game hasn't handed DLSS (Vulkan) any motion data (no DLSS call seen).");
            }
            // 1.0.60: here, not under Moving the last frame (greyed out there while interpolation fills the frames, though
            // both decide the motion for interpolation too)
            if (s.warpGame)
            {
                ImGui::Indent(16.0f);
                ImGui::SliderFloat("Motion vector scale", &s.warpGameScale, 0.25f, 2.0f, "%.3f");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Leave at 1.0 (the game's motion vectors as it hands them over) -- right for nearly every game.\n"
                                                              "Change it only if moved or in-between frames visibly overshoot or fall short of the real\n"
                                                              "frames: the picture shrinks and grows as you drive forward, or jumps ahead and back as you\n"
                                                              "turn (too much motion: lower it), or still stutters the same way (too little: raise it).\n"
                                                              "A game whose vectors are in another unit than it says needs it (DriveClub-PC: 0.667).\n"
                                                              "A wrong value makes every moved frame wrong. Saved per game; Ctrl+click to type a value.");
                // 1.0.60: back to 1.0 in one click, and a reminder while it isn't
                ImGui::SameLine();
                ImGui::BeginDisabled(s.warpGameScale == 1.0f);
                if (ImGui::Button("Reset##mvscale")) s.warpGameScale = 1.0f;
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Back to 1.0: the game's motion vectors as it hands them over.");
                if (s.warpGameScale != 1.0f)
                    ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "Motion vectors scaled by %.3f -- only for a game whose vectors are off (see the tooltip).", s.warpGameScale);
                {
                    bool sc = s.warpScaleChk != 0;
                    if (ImGui::Checkbox("Check the motion vector scale (test)", &sc)) s.warpScaleChk = sc ? 1 : 0;
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Measure only: every third game frame the game's vectors at 0.5, 0.667, 1, 1.5 and 2 times (in turn)\n"
                                                                  "move the frame on to the next game frame and are compared with it wherever the picture moves.\n"
                                                                  "Shown here and in the log every 5 s as each scale's error against 1.0 -- the lowest is the scale\n"
                                                                  "this game needs. Nothing shown changes. Needs depth; not with frame generation.\n"
                                                                  "FrameWarpGameMotionScaleCheck, 1.0.76 test.");
                    if (s.warpScaleChk)
                    {
                        char tt[220];
                        gvk::ScaleTextNow(tt, sizeof(tt));
                        ImGui::TextDisabled("%s", tt[0] ? tt : "(measuring -- drive or turn the camera)");
                    }
                }
                {
                    bool ks = s.warpShade != 0;
                    if (ImGui::Checkbox("Keep shadows with the object (test)", &ks)) s.warpShade = ks ? 1 : 0;
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("A shadow or a reflection stays with a car or a character while the ground under it moves away, but the\n"
                                                                  "game's motion is the ground's: moved flashes carried the shadow off, the rendered ones had it back,\n"
                                                                  "and it flickered behind the car. On: where the light and dark stayed in place between two frames,\n"
                                                                  "a moved flash keeps it in place and moves only the ground's texture.\n"
                                                                  "Costs GPU time. A HUD that isn't captured can leave a faint edge beside it on moving ground.\n"
                                                                  "Needs the game's motion with its depth. FrameWarpKeepShadows, 1.0.77 test.");
                }
                {
                    bool ce = s.warpContact != 0;
                    if (ImGui::Checkbox("Keep contact edges with the object (test)", &ce)) s.warpContact = ce ? 1 : 0;
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Where a car or a foot meets the ground, the two are almost at the same depth: the ground's motion\n"
                                                                  "was taken over the edge and the object's lower outline streamed off with the road (a moving\n"
                                                                  "shadow), and ground coming out from under it was filled with copies of the object.\n"
                                                                  "On: Edge dilation only takes the motion of something clearly in front, and such ground stays in\n"
                                                                  "place. FrameWarpContactEdges, 1.0.76 test.");
                    if (s.warpContact)
                    {
                        ImGui::SameLine();
                        bool vd = s.warpVecDebug != 0;
                        if (ImGui::Checkbox("Show it##contactdbg", &vd)) s.warpVecDebug = vd ? 1 : 0;
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Tints moved flashes magenta where uncovered ground is kept in place. Only for looking.\n"
                                                                      "(The same switch as 'Show where it is used': FrameWarpVectorsDebug.)");
                    }
                }
                // 1.0.60 test: the HUD capture (vulkan/bfi_hudcap_vk.h)
                bool hc = s.hudCapture != 0;
                if (ImGui::Checkbox("Keep the HUD still (HUD capture)", &hc)) s.hudCapture = hc ? 1 : 0;
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("With the game's own motion: the game's frame is copied right before and after it\n"
                                      "draws its HUD, and where the two differ frame warp holds the picture still -- the HUD isn't\n"
                                      "moved with the scene. For games that draw the HUD over the finished picture in passes of their\n"
                                      "own (Uncharted, DriveClub). It can be turned on and off while the game runs.");
                ImGui::Unindent(16.0f);
            }
            // Frame interpolation (as DX 1.0.51): the one choice of how a missing frame is filled; the list shows Automatic second
            {
                static const int toIni[5] = { 0, 0, 3, 1, 2 }, toUi[4] = { 0, 3, 4, 2 };   // second: Halfway (1.0.80)
                int ui = !s.warpInterp && s.warpHalf ? 1 : toUi[std::max(0, std::min(3, s.warpInterp))];
                if (ImGui::Combo("Frame interpolation", &ui, "Off: move the last frame (no added latency)\0Halfway: half a frame later\0Automatic\0Only the missing frames\0Even pacing\0"))
                { s.warpInterp = toIni[ui]; s.warpHalf = ui == 1; }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("How a strobe cycle without a new game frame is filled.\n"
                                                              "Off: the last frame is moved along the motion (frame warp's fill). No added latency; a\n"
                                                              "guess where something uncovers the background (ghost edges behind moving things).\n"
                                                              "Halfway: every flash half a game frame later. Part of them are drawn between two finished\n"
                                                              "frames, the others move the last one half a frame at most.\n"
                                                              "On: at the first missing frame the presenter falls one game frame behind (about 17 ms more\n"
                                                              "latency at 60 fps) and draws each gap between the two finished frames around it -- what one\n"
                                                              "of them hides, the other shows, so nothing is made up. Back to the newest frame once the\n"
                                                              "game has held the strobe rate for 10 s (longer if it is\n"
                                                              "soon needed again). Needs the game's motion vectors and depth (DLSS,\n"
                                                              "64-bit), and no frame generation; elsewhere the last frame is moved.\n"
                                                              "Only the missing frames: frames as rendered, each missing one replaced by a picture between\n"
                                                              "the two around it (best near the strobe rate). Even pacing: every strobe cycle at its point in\n"
                                                              "time (smoothest well below it, a little softer). Automatic: the first near the strobe rate\n"
                                                              "(the start), even pacing below about 88%%, back after 10 s at 95%% or more; from the third\n"
                                                              "switch it stays on even pacing (remembered per game). Best from about 45-50 fps up: further\n"
                                                              "below, errors of the game's motion at edges are moved far enough to show (outlines).");
                if (s.warpInterp)
                {
                    const int ip = st.ipNow;
                    ImGui::TextDisabled("%s", ip == -1 ? "Not with frame generation: the last frame is moved instead." :
                                              ip == -2 ? "Needs the game's motion vectors and depth (above): the last frame is moved instead." :
                                              ip == 1 ? "In use: one frame behind, only the missing frames drawn between two." :
                                              ip == 2 ? "In use: one frame behind, even pacing." :
                                              "Ready: frames as rendered until one is missing.");
                }
            }
            // Moving the last frame: Off, and wherever interpolation can't run; greyed out while it fills the missing frames
            ImGui::SeparatorText("Moving the last frame");
            const bool moveIdle = s.warpInterp && st.ipNow >= 0;
            {
                if (moveIdle) ImGui::TextDisabled("Not used: frame interpolation fills the missing frames.");
                else if (s.warpInterp) ImGui::TextDisabled("In use: frame interpolation can't run here (%s).", st.ipNow == -1 ? "frame generation" : "no game motion");
                ImGui::BeginDisabled(moveIdle);
                ImGui::Indent(16.0f);
                ImGui::SliderFloat("Furthest ahead (game frames)", &s.warpMax, 0.25f, 1.5f, "%.2f");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("A frame is never shown further ahead than this. Lower = fewer errors, but a\n"
                                                              "missing frame is only partly filled.");
                ImGui::SliderInt("Only from (% of the strobe rate)", &s.warpMinRate, 30, 95);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Frame warp works while the game makes at least this share of the strobe rate\n"
                                                              "(75%% of a 60 Hz strobe = 45 fps). Below it frames repeat as without it: the\n"
                                                              "further a frame has to be moved, the more errors show. Once on, it stays on down to 5 points\n"
                                                              "below this, so a frame rate right at the limit doesn't switch it on and off. 30-95.\n"
                                                              "With the frame rate cap a lower cap goes before it (e.g. 40 fps works at 75%%).");
                if (s.warpGame)
                {
                    bool ev = s.warpEven != 0;
                    if (ImGui::Checkbox("Even pacing", &ev)) s.warpEven = ev ? 1 : 0;
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("With the game's own motion only: every strobe cycle shows the picture where the game's motion\n"
                                                                  "is at that moment, not just the cycles without a new frame, so every step on screen is the same.\n"
                                                                  "Frames are moved a little all the time: any error shows on every flash, and the further the\n"
                                                                  "game is from the strobe rate, the further frames are moved. Made for the frame rate cap (e.g. 40\n"
                                                                  "or 45 fps, or Automatic), and good just under the strobe rate (55-59 fps on a 60 Hz strobe). Games\n"
                                                              "without the game's motion fill missing frames as usual. Off by default.\n"
                                                                  "Every flash is drawn moved: more GPU time than filling missing frames (see the settings guide).");
                    bool en = s.warpEaseNoFg != 0;
                    if (ImGui::Checkbox("Ease off as the motion slows", &en)) s.warpEaseNoFg = en ? 1 : 0;
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("With the game's own motion, without frame generation too: a filled flash is moved less as the\n"
                                                                  "game's motion slows (each point's motion against the frame before), so a camera coming to a\n"
                                                                  "stop isn't carried past it and snapped back. With frame generation it is always on.");
                    ImGui::SliderFloat("Ease off strength", &s.warpEaseStr, 0.0f, 3.0f, "%.2f");
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How much less a filled flash is moved as the motion slows. 0 = not at all, 1 = as before\n"
                                                                  "1.0.49, 2-3 = much less as soon as the camera slows: less overshoot when it stops (worth it in\n"
                                                                  "first-person games, where the whole picture moves with the camera, and with a CRT shader, whose\n"
                                                                  "scanlines make an overshoot easy to see), but a slowing pan is filled less too.");
                    bool gf = s.warpGameFg != 0;
                    if (ImGui::Checkbox("Also with frame generation", &gf)) s.warpGameFg = gf ? 1 : 0;
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The game's motion vectors are for the frames it renders, not the ones frame generation\n"
                                                                  "adds in between, so on those the edges of moving things double up. Off by default: with\n"
                                                                  "frame generation on, frame warp uses the motion measured from the picture.");
                    if (s.warpGameFg)
                    {
                        ImGui::SliderFloat("Furthest ahead with frame generation", &s.warpMaxGameFg, 0.1f, 1.5f, "%.2f");
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("With the game's own motion and frame generation on, a frame is never shown\n"
                                                                      "further ahead than this (shown frames). Further out it overshoots and snaps back.");
                    }
                }
                {
                    bool ie = s.warpInputEase != 0;
                    if (ImGui::Checkbox("Ease off when the controller and mouse let go (test)", &ie)) s.warpInputEase = ie ? 1 : 0;
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("As soon as both sticks are back in the middle and the mouse is still, a filled flash is\n"
                                                                  "moved less and less, instead of waiting for the game's frames to show the camera slowing:\n"
                                                                  "less overshoot and snap-back when you stop turning, most of all at lower frame rates.\n"
                                                                  "The controller is read through XInput, and a DualSense (also Edge, DualShock 4) directly,\n"
                                                                  "read only. Something moving on its own while you hold still is filled less too.\n"
                                                                  "FrameWarpInputEase, 1.0.64 test. 64-bit games.");
                    if (s.warpInputEase)
                    {
                        ImGui::Indent(16.0f);
                        ImGui::SliderFloat("How quickly (ms)", &s.warpInputEaseMs, 20.0f, 300.0f, "%.0f");
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("How long the move takes to fall to about a third after you let go. Shorter stops sooner\n"
                                                                      "(less overshoot, but a camera the game still slows on its own is filled less); longer is\n"
                                                                      "closer to warp without it. FrameWarpInputEaseMs, default 60.");
                        ImGui::Unindent(16.0f);
                    }
                    bool wp = s.warpWholePx != 0;
                    if (ImGui::Checkbox("Whole pixels (test)", &wp)) s.warpWholePx = wp ? 1 : 0;
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("A moved flash takes each pixel whole from the game's frame instead of blending it from the\n"
                                                                  "pixels around the spot it moved to. The moved picture stays exactly as sharp as one shown as\n"
                                                                  "rendered, but fine detail steps by whole pixels. FrameWarpWholePixels, 1.0.64 test.");
                }
                ImGui::SliderFloat("Snap moves across (px)", &s.warpSnapX, 0.0f, 16.0f, s.warpSnapX > 0.0f ? "%.2f" : "off");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Moves are rounded to whole steps of this many pixels sideways. With a CRT shader, set it\n"
                                                              "to the mask's width so the mask stays in place. 0 = off. Ctrl+click to type a value.");
                ImGui::SliderFloat("Snap moves up and down (px)", &s.warpSnapY, 0.0f, 16.0f, s.warpSnapY > 0.0f ? "%.2f" : "off");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Moves are rounded to whole steps of this many pixels up and down. With a CRT shader, set\n"
                                                              "it to the scanline width. 0 = off. Ctrl+click to type a value.");
                ImGui::Unindent(16.0f);
                ImGui::EndDisabled();
            }
            ImGui::SeparatorText("Both ways");
            {
                // 1.0.60 test: the HUD probe (vulkan/bfi_hudprobe_vk.h)
                if (vhp::Running()) ImGui::TextDisabled("Logging how the game draws its HUD ...");
                else if (ImGui::Button("Log how the game draws its HUD (test)")) vhp::Start();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("1.0.60 test. Writes to the log what the game's command buffers of 3 frames, a second\n"
                                                              "apart, do with its swap chain images and images their size: rendering begun, draws,\n"
                                                              "clears, copies and blits. For finding where the game draws its HUD over the finished\n"
                                                              "scene. Press it in play, with the HUD on screen. Nothing on the screen changes.");
                if (!vhp::Running() && vhp::Done() > 0) { ImGui::SameLine(); ImGui::TextDisabled("(logged)"); }
            }
            {
                bool sp = s.warpStillPre != 0;
                if (ImGui::Checkbox("Find the HUD before ReShade's effects", &sp)) s.warpStillPre = sp ? 1 : 0;
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("What stands still on the screen (a HUD, text) is found in the game's frame from before\n"
                                                              "ReShade's effects, so a CRT shader's blur and glow over the HUD don't make it look as if\n"
                                                              "it moved (it broke up on filled flashes). Only while an effect is on. Switched on, it\n"
                                                              "takes effect when the game next recreates its swap chain (a resolution or mode change).");
            }
            if (ImGui::SliderFloat("Edge dilation (depth texels)", &s.warpDilate, 0.0f, kDilMax, s.warpDilate > 0.0f ? "%.1f" : "off"))
                s.warpDilate = std::round(s.warpDilate * 2.0f) * 0.5f;   // half steps
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("With the game's motion: each point takes the motion of the nearest thing within this many of\n"
                                                          "the game's depth texels, so the edges of what is in front move with it instead of staying\n"
                                                          "behind with the background (outlines around characters). Higher reaches further, for\n"
                                                          "things close to the camera; too high and the background next to an edge moves with it\n"
                                                          "(a halo), so above 3 switch Automatic edge dilation on. Up to 10. 1 by default, 0 = off.");
            {
                bool mf = s.warpMeasFix != 0;
                if (ImGui::Checkbox("Measured motion where the game's is wrong (test)", &mf)) s.warpMeasFix = mf ? 1 : 0;
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("With the game's motion: the motion is also measured from the picture, and where the two\n"
                                                              "disagree on the whole of something in front of what lies behind it (a character), the\n"
                                                              "measured motion is used. Only for a game whose character stutters while the scene moves\n"
                                                              "smoothly (his vectors don't fit his movement on screen); leave it off otherwise. Walls,\n"
                                                              "ground and fog keep the game's vectors. Frame warp and frame interpolation; Edge dilation\n"
                                                              "helps (e.g. 5). Costs the measuring. FrameWarpMeasuredWhereWrong, 1.0.75 test.");
                if (s.warpMeasFix)
                {
                    bool vd = s.warpVecDebug != 0;
                    if (ImGui::Checkbox("Show where it is used (test)", &vd)) s.warpVecDebug = vd ? 1 : 0;
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Tints moved flashes: orange where the measured motion is used, yellow where the two motions\n"
                                                                  "disagree but the game's is kept (nothing in front). Only for looking. FrameWarpVectorsDebug.");
                }
            }
            {
                bool da = s.warpDilAuto != 0;
                if (ImGui::Checkbox("Automatic edge dilation", &da)) s.warpDilAuto = da ? 1 : 0;
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("The reach set above becomes the most: around each edge it is 1 depth texel plus how far\n"
                                                              "the thing in front moves on the screen (or against what is behind it, if that is less),\n"
                                                              "times how far frames are being moved. A character the camera follows: the edge stays close;\n"
                                                              "one crossing the screen fast: it reaches further. The reach set above is the most it\n"
                                                              "uses: 2-3 suits most games, 10 smears far too much (Oblivion Remastered).");
                if (s.warpDilAuto) { ImGui::SameLine(); ImGui::TextDisabled("(frames moved up to %.2f lately)", g_dilAhead.load()); }
                {
                    static const char *const kTuneNames[] = { "Off", "Measure only", "Adjust Edge dilation" };
                    int tm = s.warpTune;
                    if (ImGui::Combo("Self-tune (test)", &tm, kTuneNames, 3)) s.warpTune = tm;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("With the game's motion and depth: every third game frame, Edge dilation one texel less,\n"
                                                              "as used and one more are each used to move the frame on to the next game frame, and compared\n"
                                                              "with it where depth edges move (outlines, halos). The errors are shown here and in the log\n"
                                                              "every 3 s -- lower is better. Costs three small extra passes then. Not with frame generation.\n"
                                                              "Adjust: Edge dilation follows the scores half a texel at a time (the slider above is only\n"
                                                              "where it starts), less the lean below, and is kept for the game. Once it has settled it stops measuring and\n"
                                                              "only checks again every few minutes. FrameWarpSelfTune, 1.0.76 test.");
                if (s.warpTune == 2)
                {
                    if (ImGui::SliderFloat("Prefer less dilation", &s.warpTuneLean, 0.0f, 2.0f, "%.1f texels"))
                        s.warpTuneLean = std::round(s.warpTuneLean * 2.0f) * 0.5f;
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Edge dilation used this much lower than where the scores are best: the scores count every\n"
                                                                  "misplaced pixel alike, while under BFI the strip dilation drags along shows more than a\n"
                                                                  "thin outline. 0.5 by default. FrameWarpSelfTuneLean.");
                }
                if (s.warpTune)
                {
                    char tt[200];
                    gvk::TuneTextNow(tt, sizeof(tt));
                    ImGui::TextDisabled("%s", tt[0] ? tt : "(no moving depth edges measured yet)");
                }
            }
            {
                int em = s.warpEdge;
                if (ImGui::Combo("Screen edges", &em, "Fade the move\0Mirror the picture\0Repeat the edge\0")) s.warpEdge = em;
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("A moved flash needs picture from beyond the screen's edge on the side new picture comes in\n"
                                                              "from. Fade (default): the move eases off toward that edge, so nothing has to be made up (the\n"
                                                              "strip moves a little less than the rest). Mirror: the picture next to the edge is reflected\n"
                                                              "into it. Repeat: the edge's last pixels are stretched over the strip, a smear as wide as the\n"
                                                              "move (before 1.0.45).");
                ImGui::SliderFloat("Zoom in (screen edges)", &s.warpZoom, 0.0f, 8.0f, s.warpZoom > 0.0f ? "%.1f %%" : "off");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("The picture is zoomed in by this much on every flash, so a margin around the screen is hidden\n"
                                                              "and a moved flash takes what a pan brings in from there: real picture instead of the fade,\n"
                                                              "mirror or repeat above (those still cover a pan wider than the margin). 2-3 %% to start;\n"
                                                              "more costs a little sharpness. The whole picture is zoomed, HUD included, so HUD at the\n"
                                                              "screen's corners is cut a little. With CRT-Standalone in ReShade, use its geometry zoom\n"
                                                              "instead: zooming here would scale its mask and scanlines too (moire). With the CRT hand-off\n"
                                                              "the mask is drawn after the zoom, so this one is fine. 0 = off. FrameWarpZoom.");
            }
            if (s.warpGame)
            {
                bool pl = s.warpPauseLb != 0;
                if (ImGui::Checkbox("Pause in letterboxed cutscenes", &pl)) s.warpPauseLb = pl ? 1 : 0;
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("No frame warp while a cutscene is letterboxed through DLSS (its output smaller than the\n"
                                                              "screen): its quick cuts between camera angles have no motion to follow. Only after\n"
                                                              "full-screen play in the same session, and not once a letterbox has lasted 10 minutes\n"
                                                              "(play, in a game letterboxed by design). Right after a camera cut the game flags,\n"
                                                              "frames are never filled either way.");
            }
            ImGui::Unindent(16.0f);
        }
        ImGui::Combo("Frame pacing", &s.pacingMode, "Smooth (every game frame once, in order)\0Lowest latency (newest frame)\0");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Lowest latency shows the newest frame -- best at the Refresh cap, and needed to time the\nframe start. Smooth holds up to one finished frame in reserve (about one refresh more latency)\nso every frame is lit once and in order -- it only helps at the Half or Quarter cap.");
        if (s.pacingMode == 0)
        {
            ImGui::Indent(16.0f);
            bool cu = s.smoothCatchUp != 0;
            if (ImGui::Checkbox("Catch up after a hitch", &cu)) s.smoothCatchUp = cu ? 1 : 0;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Off (default): after a game hitch the presenter stays one frame behind (about one cycle\n"
                                                          "more latency) and shows every frame once, in order.\n"
                                                          "On: when two finished frames keep waiting, one is skipped to get back to the lowest\n"
                                                          "latency -- a second stutter shortly after the first.");
            ImGui::Unindent(16.0f);
        }
        bool aa = s.autoAhead != 0;
        if (ImGui::Checkbox("Automatic frames ahead (1, or 2 while the game misses cycles)", &aa)) s.autoAhead = aa ? 1 : 0;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("How many frames the game may queue on the GPU ahead of the screen.\n1 = lowest input lag (like a low-latency mode); 2 if the frame rate drops.");
        ImGui::Indent(16.0f);
        if (!s.autoAhead) ImGui::SliderInt("Max frames ahead (0 = off)", &s.maxAhead, 0, 3);
        else ImGui::TextDisabled("Frames ahead in use: %d", st.aheadInUse);
        ImGui::Unindent(16.0f);
        ImGui::TextDisabled("Fine-tuning (later release at Refresh rate, the just-in-time margin): Advanced.");
    }

    // ================================================================ 4. status
    if (st.managed && ImGui::CollapsingHeader("Status", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Text("Game: %.1f fps   Refreshes: %.1f/s   Frame age: %.1f ms", st.gameFps, st.refreshHz, st.frameAgeMs);

        ImGui::Text("Uneven strobe cycles: %d/s (a frame repeated %d, frames skipped %d)",
                    st.unevenRep + st.unevenSkip, st.unevenRep, st.unevenSkip);
        ImGui::Text("Late refreshes: %d/s", st.late);
        ImGui::Text("Presenter: %s   Output: %s   Format: %d   %ux%u, %u game images, %u real",
                    st.running ? "running" : "stopped", OutName(st.outType), st.format, st.width, st.height, st.images, st.realImages);
        ImGui::Text("Presenter queue: %s", st.queueInfo[0] ? st.queueInfo : st.sharedQueue ? "shared with the game (no spare queue)" : "its own");
    }

    // ================================================================ 5. advanced
    if (ImGui::CollapsingHeader("Advanced"))
    {
        // ---------------------------------------------------------- latency fine-tuning (moved from Frame pacing)
        ImGui::SeparatorText("Latency fine-tuning");
        bool lr = s.laterRelease != 0;
        const bool lrFg = s.gameCap == 1 && st.rfxLimitUs > 0;   // Reflex's frame limit holds the game: later release idles
        ImGui::BeginDisabled(lrFg);
        if (ImGui::Checkbox("Later release at the Refresh rate cap (Lowest latency, no frame generation)", &lr)) s.laterRelease = lr ? 1 : 0;
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Lets the game start each frame just in time for the refresh that shows it, instead of\na full refresh earlier, so its input is read later -- up to ~5 ms less latency in games\nthat render well within a refresh. Does nothing while frames take nearly a whole refresh. Off by default.");
        ImGui::EndDisabled();
        if (lrFg) { ImGui::SameLine(); ImGui::TextDisabled("(not used: Reflex's frame limit paces this game)"); }
        else if (s.laterRelease && s.gameCap == 1)
        {
            static const char *kLrNames2[] = { "off (needs Wait for vblank and Lowest latency)", "measuring", "active", "at its limit (frames finish too close to the refresh)" };
            ImGui::Indent(16.0f);
            ImGui::TextDisabled("%s", kLrNames2[st.lrState & 3]);
            ImGui::Unindent(16.0f);
        }
        ImGui::SliderFloat("Just-in-time safety margin (ms)", &s.laterReleaseMs, 0.5f, 5.0f, "%.1f");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("How long before its refresh a game frame is due when the game is released just in time\n(just-in-time release below the refresh rate, later release at it). Widened by itself when frames miss.");
        bool rs = s.reflexAtSleep != 0, ra = s.reflexAlign != 0;
        if (ImGui::Checkbox("Pace Reflex games at their Reflex sleep (without frame generation)", &rs)) s.reflexAtSleep = rs ? 1 : 0;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("When the automatic frame cap holds a game with Reflex to one frame per strobe cycle, the game\n"
                                                      "waits in its Reflex sleep, before it reads input, instead of in its present with the finished\n"
                                                      "frame waiting (as the DX add-on, ReflexLimitAtSleep). With frame generation that limit is always used.");
        if (ImGui::Checkbox("Line Reflex's frame limit up with the flash", &ra)) s.reflexAlign = ra ? 1 : 0;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Without frame generation, at Lowest latency pacing: the moment the game starts each frame is\n"
                                                      "moved so the frame is ready just before the lit refresh picks it, instead of waiting there for\n"
                                                      "up to a whole strobe cycle (as the DX add-on, ReflexAlign). With it off, frames ready more than\n"
                                                      "8 ms before the pick are still moved to 5 ms before it once (ReflexAlignCoarse=1 in the ini).");
        {
            bool fr = s.fgReflexFix != 0;
            if (ImGui::Checkbox("Free frame generation when Reflex holds it back", &fr)) s.fgReflexFix = fr ? 1 : 0;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("With NVIDIA frame generation, the driver's Reflex counts the presenter's own presents too and can hold\n"
                                                          "the game well below its frame rate with the GPU half idle. On: when that happens, the driver's low\n"
                                                          "latency mode is switched off while frame generation runs, and on again if the frame rate doesn't\n"
                                                          "rise. On by default. FrameGenReflexFix (2 = always, without trying).");
            if (st.fgActive && s.fgReflexFix)
            {
                static const char *kFr[] = { "(not needed)", "(trying)", "(in use)", "(made no difference here)" };
                ImGui::SameLine(); ImGui::TextDisabled("%s", kFr[std::max(0, std::min(3, fgr::state.load()))]);
            }
        }
        ImGui::SeparatorText("Presenter");
        bool vb = s.pacing != 0;
        if (ImGui::Checkbox("Wait for vblank", &vb)) s.pacing = vb ? 1 : 0;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("One present per refresh, nothing queued: lowest latency. Needed by just-in-time release.");
        bool tb = s.threadBoost != 0;
        if (ImGui::Checkbox("Multimedia scheduler for the presenter thread (applies at the next start)", &tb)) s.threadBoost = tb ? 1 : 0;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Registers the presenter thread with Windows' Multimedia Class Scheduler (the one audio and\n"
                                                      "the desktop compositor use), which runs it ahead of every normal thread, the game's included.\n"
                                                      "A late strobe flickers; a late game frame is only a stutter. On by default; the log says\n"
                                                      "whether it took effect. Power throttling is turned off for the thread either way.");
        ImGui::Combo("Presenter GPU priority (applies at the next game start)", &s.queuePriority, "Normal\0High\0Realtime (if allowed, else high)\0");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Runs the presenter's GPU work on a compute queue of its own at a raised global priority,\n"
                                                      "so the strobe is drawn ahead of the game's GPU work. Needs a compute queue family the game\n"
                                                      "doesn't use itself. Realtime needs the right from Manager > GPU priority (else high).\n"
                                                      "The line above says what the presenter got.");
        {
            static const char *kQa[] = { "Off", "On", "Automatic" };
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
            ImGui::Combo("Queue one refresh ahead (Wait for vblank on, 3 presenter buffers)", &s.queueAhead, kQa, 3);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Keeps one extra finished refresh queued, so a draw delayed by the game's GPU work is\n"
                                                          "covered instead of the display holding a lit or dark refresh (a flash). +1 refresh\n"
                                                          "(~8 ms) of latency. For GPU-heavy games that flash.\n"
                                                          "Automatic (1.0.57): on once refreshes are being missed (3 of 10 s), off again after 30 s without\n"
                                                          "one once the GPU is below 90 %% (it stays on while the GPU is busier). Not while a frame\n"
                                                          "limiter or VRR holds the presenter. Each switch is logged. Off by default.");
            if (s.queueAhead == 2) { ImGui::SameLine(); ImGui::TextDisabled(st.qaAuto ? "(on now)" : "(off now)"); }
        }
        if ((s.queueAhead == 1 || (s.queueAhead == 2 && st.qaAuto)) && st.managed)
            ImGui::Text("Queue ahead: %d re-primed, %d drained per second", st.qaPrimes, st.qaSkips);
        bool qd = s.queueDark != 0;
        if (ImGui::Checkbox("Queue the dark refresh with the lit one (Wait for vblank on, 3 presenter buffers)", &qd)) s.queueDark = qd ? 1 : 0;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The refresh after the lit one shows the same game frame, so it is drawn and queued right after\n"
                                                      "the lit one: a stall while it is drawn has two refreshes of room instead of one. No added\n"
                                                      "latency. Switches itself off if the queued present keeps waiting. Not with Queue one refresh ahead.");
        ImGui::SliderInt("Presenter buffers (applies when the swap chain is next created)", &s.presBuffers, 2, 4);
        {
            bool fx = s.vkExclusive != 0;
            if (ImGui::Checkbox("Exclusive fullscreen for the presenter (applies at the next game start)", &fx)) s.vkExclusive = fx ? 1 : 0;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("The presenter's own swap chain in exclusive fullscreen (VK_EXT_full_screen_exclusive).\n"
                                                          "Windows then flips its frames straight to the display: opening an overlay (RivaTuner's OSD,\n"
                                                          "ReShade's menu) can't move presentation into the desktop compositor, where the strobe\n"
                                                          "loses its timing and flashes until the game restarts. The game's own window mode is unchanged.\n"
                                                          "Needs a window that covers the whole screen (borderless or fullscreen).");
            int fs;
            { std::lock_guard<std::mutex> l(g_cfgLock); fs = g_status.fseState; }
            ImGui::SameLine();
            ImGui::TextDisabled("%s", fs < 0 ? "(off)" : fs ? "(held)" : "(not held -- alt-tab or window not fullscreen)");
            bool ar = s.vkAutoRecover != 0;
            if (ImGui::Checkbox("Recover presentation automatically", &ar)) s.vkAutoRecover = ar ? 1 : 0;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("After a window covered the game (a launcher's splash screen) or this menu was open, Windows can\n"
                                                          "stop showing the presenter's frames straight on the display: the strobe loses its timing and\n"
                                                          "flashes until the swap chain is made again. When that lasts 3 seconds the game is asked to\n"
                                                          "rebuild its swap chain (a short pause; at most every 20 s). By hand: Ctrl+Shift+O.");
        }
        bool fh = s.flashHints != 0;
        if (ImGui::Checkbox("Flash hints (suggest the next step when the strobe keeps flashing)", &fh)) s.flashHints = fh ? 1 : 0;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("When refreshes are missed in 3 of 10 seconds (loading doesn't count), the status box\n"
                                                      "suggests one step at a time: 4 presenter buffers, Queue one refresh ahead, then\n"
                                                      "lighter game settings.");
        bool hg = s.hitchGuard != 0;
        if (ImGui::Checkbox("Hitch guard (pause BFI during loading and missed refreshes)", &hg)) s.hitchGuard = hg ? 1 : 0;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("While the presenter misses refreshes or the game delivers no new frame for the loading\ntime, every refresh is shown at the strobe's average brightness instead of strobing.");
        if (s.hitchGuard)
        {
            ImGui::Indent(16.0f);
            ImGui::SliderInt("Loading: no new frame for (ms)", &s.hitchGapMs, 150, 5000);
            ImGui::Unindent(16.0f);
        }
        ImGui::Text("Game frames that waited for the presenter: %d/s (should be 0)", st.slotWaits);
        ImGui::Text("Refreshes reusing an already-drawn buffer: %d/s", st.reused);
    }

    // ================================================================ footer
    ImGui::Separator();
    bool lg = s.log != 0;
    if (ImGui::Checkbox("Timing log (new BFIPresenterVK_log_<date>_<time>.csv each time it is switched on)", &lg)) s.log = lg ? 1 : 0;
    if (memcmp(&s, &before, sizeof(Settings)) != 0)
    {
        std::lock_guard<std::mutex> l(g_cfgLock);
        // the file was read meanwhile: its values stand, this frame's change in the window is dropped
        if (cfgGen == g_cfgGen.load()) g_shared = s; else s = g_shared;
    }
    if (ImGui::Button("Save to BFIPresenter.ini")) SaveSettings(s);
    ImGui::SameLine();
    if (ImGui::Button("Reload ini")) LoadShared();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Everything as BFIPresenter.ini has it: changes made here and not saved are dropped.");
    bool ar = s.autoReload != 0;
    if (ImGui::Checkbox("Pick up changes to the ini", &ar))
    {
        std::lock_guard<std::mutex> l(g_cfgLock);
        g_shared.autoReload = ar ? 1 : 0;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("BFIPresenter.ini saved in an editor while the game runs is picked up within a second or two.\n"
                                                  "Only what you changed in the file is taken: changes made here and not saved stay.\n"
                                                  "An editor left open from before a Save here still has the old values: saving there\n"
                                                  "brings them back. AutoReloadIni.");
    KofiButton();
    ImGui::TextDisabled("Use ENABLE_DECAY=0 in CRT-Standalone. Fixed 120 Hz, VRR off.");
}

// Registration goes straight to ReShade's exports (not the reshade.hpp
// helpers, which remember the first ReShade module for good): emulators
// destroy and recreate their Vulkan instance per game, the loader unloads and
// reloads ReShade's layer with it, and the settings window must be added to
// the new ReShade each time.
static std::mutex g_rsLock;
static HMODULE    g_rsModule = nullptr;     // ReShade we are registered with
static HMODULE FindReShade()
{
    HMODULE mods[1024];
    DWORD bytes = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &bytes)) return nullptr;
    const DWORD n = std::min<DWORD>(bytes, sizeof(mods)) / sizeof(HMODULE);
    for (DWORD i = 0; i < n; i++)
        if (GetProcAddress(mods[i], "ReShadeRegisterAddon") && GetProcAddress(mods[i], "ReShadeRegisterOverlay")) return mods[i];
    return nullptr;
}
static void TryRegisterReShade()
{
    std::lock_guard<std::mutex> l(g_rsLock);
    HMODULE rs = FindReShade();
    if (!rs)
    {
        static bool logged = false;
        if (!logged) { logged = true; LOGI("BFI Presenter: ReShade (with add-on support) not found -- no settings window; edit BFIPresenter.ini"); }
        return;
    }
    if (rs == g_rsModule) return;
    auto reg   = (bool (*)(HMODULE, uint32_t))(void *)GetProcAddress(rs, "ReShadeRegisterAddon");
    auto imgui = (const imgui_function_table *(*)(uint32_t))(void *)GetProcAddress(rs, "ReShadeGetImGuiFunctionTable");
    auto ov    = (void (*)(const char *, void (*)(reshade::api::effect_runtime *)))(void *)GetProcAddress(rs, "ReShadeRegisterOverlay");
    const imgui_function_table *table = imgui ? imgui(IMGUI_VERSION_NUM) : nullptr;
    if (!reg || !ov || !table || !reg(g_module, RESHADE_API_VERSION))
    {
        LOGW("BFI Presenter: this ReShade version does not accept the add-on -- no settings window");
        return;
    }
    imgui_function_table_instance() = table;
    ov("BFI Presenter (Vulkan)", draw_overlay);
    // the in-game OSD: ReShade's overlay event, every frame
    if (auto ev = (void (*)(reshade::addon_event, void *))(void *)GetProcAddress(rs, "ReShadeRegisterEvent"))
    {
        ev(reshade::addon_event::reshade_overlay, (void *)&on_osd);
        ev(reshade::addon_event::reshade_begin_effects, (void *)&on_begin_effects);   // FrameWarpStillBeforeEffects
        ev(reshade::addon_event::reshade_overlay, (void *)&on_overlay_window);               // and while ReShade's window is open
        ev(reshade::addon_event::reshade_finish_effects, (void *)&crtvk::on_finish);   // CRT hand-off
        ev(reshade::addon_event::reshade_open_overlay, (void *)&on_open_overlay);
    }
    static bool pinned = false;
    if (!pinned)
    {
        // ReShade calls into this module: never let the loader unload it.
        HMODULE h = nullptr;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)(void *)&TryRegisterReShade, &h);
        pinned = true;
    }
    LOGI("BFI Presenter: settings window added to the ReShade overlay%s", g_rsModule ? " (ReShade was reloaded)" : "");
    g_rsModule = rs;
}
// Called when the game's last Vulkan instance goes: ReShade's layer may be
// unloaded right after, so take the window off while it is still there.
static void UnregisterReShade()
{
    std::lock_guard<std::mutex> l(g_rsLock);
    if (!g_rsModule) return;
    auto uov = (void (*)(const char *, void (*)(reshade::api::effect_runtime *)))(void *)GetProcAddress(g_rsModule, "ReShadeUnregisterOverlay");
    auto ureg = (void (*)(HMODULE))(void *)GetProcAddress(g_rsModule, "ReShadeUnregisterAddon");
    if (uov) uov("BFI Presenter (Vulkan)", draw_overlay);
    if (auto uev = (void (*)(reshade::addon_event, void *))(void *)GetProcAddress(g_rsModule, "ReShadeUnregisterEvent"))
    {
        uev(reshade::addon_event::reshade_overlay, (void *)&on_osd);
        uev(reshade::addon_event::reshade_begin_effects, (void *)&on_begin_effects);
        uev(reshade::addon_event::reshade_overlay, (void *)&on_overlay_window);
        uev(reshade::addon_event::reshade_finish_effects, (void *)&crtvk::on_finish);
        uev(reshade::addon_event::reshade_open_overlay, (void *)&on_open_overlay);
    }
    if (ureg) ureg(g_module);
    g_rsModule = nullptr;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) { g_module = hModule; DisableThreadLibraryCalls(hModule); }
    return TRUE;
}
#endif
