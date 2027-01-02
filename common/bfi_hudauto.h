// BFI Presenter -- the HUD held still without being set up (HudAuto, 1.1.0 t74; no graphics API here).
// Where the HUD is taken from, the first that has it: what the game hands over itself; the game's own drawing (the HUD capture); the
// picture (what stands still over a moving scene).
//   In a game known here the capture is set the way it was found to work by hand. In any other it takes only a HUD texture of the game's
//   own, which is told apart clearly; the frame before and after the HUD, 16-bit float textures and indexed full-screen passes stay for
//   games known to need them: they once copied the wrong thing or hung a game.
//   A texture that covers most of the screen isn't used while it does.
//   A crash, a lost graphics device or a frozen game in the capture's first two minutes switches it off for that game from the next start
//   on (kept in BFIPresenter_learned.ini). A game that only ends early, with nothing seen going wrong, has to do so three times in a row.
//   (t85: a game being closed stops drawing first and may raise a fault on its way out, one it handles itself may come at any time, and a
//   load can take long with the window not answering -- Riven's HUD was switched off by one of these. A fault counts when the frames end
//   with it, a freeze from 30 s on; frames that end quietly count for nothing.)
#pragma once
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <cstring>

namespace hauto
{
enum { kTex = 1, kPair = 2, kFloat = 4, kIdx = 8, kAfter = 16, kNoScene = 32, kStill = 64, kRide = 128, kRideUi = 256 };   // kStill (t87): besides its HUD texture, what stands still in the picture is looked for too; kNoScene (t86): the scene copied before the HUD texture is blended doesn't match the frame: not used
// kRide (t88): holograms on the weapon move with it; kRideUi: what its HUD texture holds there too (not where the crosshair is in it); near: the nearness (reversed depth) of a weapon at least
struct Known { const char *exe; int what; float curve, scaleX, scaleY, offX, offY, near_ = 0.0f; };
static const Known kGames[] = {
    { "witcher3.exe", kTex, 0, 1, 1, 0, 0 },
    { "OblivionRemastered-Win64-Shipping.exe", kTex, 0, 1, 1, 0, 0 },
    { "OnimushaWotS.exe", kTex, 0, 1, 1, 0, 0 },
    { "Dungeonhaven-Win64-Shipping.exe", kTex, 0, 1, 1, 0, 0 },            // Mortal Shell
    { "Directive8020-Win64-Shipping.exe", kTex, 0, 1, 1, 0, 0 },
    { "Control_DX12.exe", kTex, 0, 1, 1, 0, 0 },
    { "RiftApart.exe", kTex, 0, 1, 1, 0, 0 },
    { "TheCallistoProtocol-Win64-Shipping.exe", kTex | kNoScene | kRide, 0, 1, 1, 0, 0, 0.015f },
    { "Returnal-Win64-Shipping.exe", kTex | kNoScene, 0, 1, 1, 0, 0 },
    { "ACU.exe", kTex, 0, 1, 1, 0, 0 },
    { "GoWR.exe", kTex | kPair, 0, 1, 1, 0, 0 },
    { "GoW.exe", kTex | kPair, 0, 1, 1, 0, 0 },
    { "007FirstLight.exe", kTex | kPair, 0, 1, 1, 0, 0 },
    { "Townfall-Win64-Shipping.exe", kTex | kPair, 0, 1, 1, 0, 0 },
    { "Hellraiser-Win64-Shipping.exe", kTex | kPair | kIdx, 0, 1, 1, 0, 0 },
    // (a frame-sized texture with only the crosshair and solid black shapes that never show as such in it; its HUD is elsewhere: from the picture)
    { "tlou-i.exe", 0, 0, 1, 1, 0, 0 },                                     // The Last of Us Part I
    // (its ammunition and menus are in the texture, the crosshair isn't: three dots of light on whatever is aimed at, part of the scene)
    { "Dead Space.exe", kTex | kStill | kRide | kRideUi, 0, 1, 1, 0, 0, 0.022f },
    { "CONTROLResonant.exe", kTex | kFloat, 0, 1, 1, 0, 0 },
    { "Exodus-Win64-Shipping.exe", kTex | kPair | kAfter, 0.075f, 0.919f, 0.922f, 1.470f, 0.180f },   // (the demo)
};
static int what = kTex;
static const Known *game = nullptr;
static float Ride() { return game && (what & kRide) ? game->near_ : 0.0f; }
static std::atomic<bool> off{false};                     // switched off for this game after it went wrong
static std::atomic<bool> wrong{false};                   // went wrong in this session
static std::atomic<bool> tried{false};                   // the capture is at work (set by the capture)
static std::atomic<bool> forget{false};                  // the settings window: try it again

static void Find(const char *exe)
{
    game = nullptr; what = kTex;
    for (const Known &k : kGames) if (exe && _stricmp(k.exe, exe) == 0) { game = &k; what = k.what; }
}
static void FindSelf()
{
    char p[MAX_PATH] = ""; GetModuleFileNameA(nullptr, p, MAX_PATH);
    const char *b = strrchr(p, '\\'); Find(b ? b + 1 : p);
}
template <class S> static bool Cap(const S &s) { return s.hudAuto ? !off.load(std::memory_order_relaxed) : s.hudCapture != 0; }
template <class S> static bool Look(const S &s) { return s.hudAuto || s.hudFind; }
struct Bend { float curve, scaleX, scaleY, offX, offY; bool on; };
template <class S> static Bend BendOf(const S &s)
{
    Bend b = { s.hudCurve, s.hudScaleX, s.hudScaleY, s.hudOffX, s.hudOffY, false };
    if (s.hudAuto) { if (game) b = { game->curve, game->scaleX, game->scaleY, game->offX, game->offY, false }; else b = { 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, false }; }
    b.on = b.curve != 0.0f || b.scaleX != 1.0f || b.scaleY != 1.0f || b.offX != 0.0f || b.offY != 0.0f;
    return b;
}
template <class S> static bool Has(const S &s, int k, int hand) { return s.hudAuto ? (what & k) != 0 : hand != 0; }

// ---- when it goes wrong. All the file's reads and writes are on a helper thread, but for Crashed (the process is going down)
static char file[MAX_PATH] = "", sect[MAX_PATH] = "";
static char crash[MAX_PATH] = "";                          // the crash record a fault of the game's leaves (dx: BFIPresenter_crash.txt); empty: none kept
static double t0 = -1.0;                                 // the capture at work since
static bool mark = false;                                // this session counts as a try in the file
static bool quiet = false; static double quietT = 0.0, hungT = -1.0, beatT = -100.0; static long long aliveAt = 0; static int base = 0;
constexpr double kWatch = 120.0, kFreeze = 30.0, kHungStrike = 10.0; constexpr int kStrikes = 3;
static void Put(const char *k, int v)
{
    char b[16]; snprintf(b, sizeof(b), "%d", v);
    if (file[0]) WritePrivateProfileStringA(sect, k, v ? b : nullptr, file);
}
static int Get(const char *k) { return file[0] ? (int)GetPrivateProfileIntA(sect, k, 0, file) : 0; }
// Once, before the capture starts. Returns whether it is switched off, for the log
static long long Clock(const FILETIME &f) { return (long long)(((unsigned long long)f.dwHighDateTime << 32 | f.dwLowDateTime) / 10000000ull - 11644473600ull); }
static long long Wall() { FILETIME f; GetSystemTimeAsFileTime(&f); return Clock(f); }
static bool Fault(long long since)                       // a fault of the game's was recorded at or after that time
{
    WIN32_FILE_ATTRIBUTE_DATA d;
    return crash[0] && GetFileAttributesExA(crash, GetFileExInfoStandard, &d) && Clock(d.ftLastWriteTime) >= since;
}
static bool Open(const char *path, const char *section, const char *crashFile = "")
{
    snprintf(crash, sizeof(crash), "%s", crashFile);
    snprintf(file, sizeof(file), "%s", path); snprintf(sect, sizeof(sect), "%s", section);
    // (ended in the capture's first two minutes: with a fault on record as its last frames came, or for the third time in a row)
    const int n = Get("HudCaptureTries");
    const bool fault = n > 0 && Fault((long long)Get("HudCaptureAlive") - 2);
    if (n >= kStrikes || fault) { Put("HudCaptureBad", 1); Put("HudCaptureTries", 0); }
    base = Get("HudCaptureTries");
    off = Get("HudCaptureBad") != 0;
    return off.load();
}
static void Mark(bool on) { if (on == mark) return; mark = on; Put("HudCaptureTries", on ? base + 1 : base); }
static void Wrong() { if (t0 >= 0.0 && !wrong.exchange(true)) { Put("HudCaptureBad", 1); Put("HudCaptureTries", 0); mark = false; } }
// The game closes in the usual way (its swap chain let go, the add-on unloaded): nothing was wrong
static void Clean() { if (mark) { mark = false; base = 0; Put("HudCaptureTries", 0); } }
// Every half second or so. hung: the game's window doesn't answer; still: no new frame comes; lost: the graphics device is gone
static void Tick(double t, bool hung, bool still, bool lost)
{
    if (forget.exchange(false)) { Put("HudCaptureBad", 0); Put("HudCaptureTries", 0); mark = false; base = 0; t0 = -1.0; off = false; wrong = false; }
    if (!file[0] || off.load() || wrong.load() || !tried.load()) return;
    if (t0 < 0.0) { t0 = t; quiet = false; hungT = -1.0; beatT = -100.0; Mark(true); }
    if (t0 > 1e17) return;                               // the two minutes are over
    if (lost) { Wrong(); return; }
    if (still)
    {
        if (!quiet) { quiet = true; quietT = t; hungT = -1.0; }
        if (hung) { if (hungT < 0.0) hungT = t; } else hungT = -1.0;
        // frames that end with a fault: a crash, also with the game's own crash window still up
        if (mark && hungT < 0.0 && t - quietT >= 1.0) { if (Fault(aliveAt - 1)) { Wrong(); return; } Mark(false); }
        if (hungT >= 0.0 && t - hungT >= kFreeze) { Wrong(); return; }
        if (hungT >= 0.0) Mark(t - hungT >= kHungStrike);          // ended by hand while it hangs: one of the three
        return;
    }
    quiet = false; hungT = -1.0;
    aliveAt = Wall();
    if (t - t0 > kWatch) { Mark(false); base = 0; Put("HudCaptureTries", 0); t0 = 1e18; return; }
    Mark(true);
    if (t - beatT >= 5.0) { beatT = t; Put("HudCaptureAlive", (int)aliveAt); }
}
}
