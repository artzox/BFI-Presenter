// Runs the add-on's and the layer's own settings code against real files (Windows or Wine): ini_test.exe <example.ini>
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include "../../common/bfi_inisync.h"
#include "../../common/bfi_keys.h"
static std::string g_log;
static void Say(const char *f, ...) { char b[4096]; va_list a; va_start(a, f); vsnprintf(b, sizeof(b), f, a); va_end(a); g_log += b; g_log += "\n"; }
#define LOGI(...) Say(__VA_ARGS__)
#define LOGW(...) Say(__VA_ARGS__)
#define LOGE(...) Say(__VA_ARGS__)
static double Now() { return GetTickCount64() * 0.001; }
namespace dx {
#include "dx_settings.inc"
}
namespace vk {
static std::string g_iniPath;
static bool IEq(const std::string &a, const std::string &b) { return _stricmp(a.c_str(), b.c_str()) == 0; }
#include "vk_settings.inc"
}
static int fails = 0;
#define CHECK(c) do { const bool ok_ = (c); printf("%s  %s\n", ok_ ? "ok  " : "FAIL", #c); if (!ok_) fails++; } while (0)
static std::string Read(const char *p) { std::string s; if (FILE *f = fopen(p, "rb")) { char b[4096]; size_t n; while ((n = fread(b, 1, sizeof(b), f)) > 0) s.append(b, n); fclose(f); } return s; }
static void Write(const char *p, const std::string &s) { FILE *f = fopen(p, "wb"); fwrite(s.data(), 1, s.size(), f); fclose(f); }
static std::string Get(const char *p, const char *k) { char v[200]; GetPrivateProfileStringA("BFI", k, "<none>", v, 200, p); return v; }
static void Hand(const char *p, const char *k, const char *v) { WritePrivateProfileStringA("BFI", k, v, p); }
static int Comments(const std::string &s) { int n = 0; for (size_t i = 0; i < s.size(); i++) if (s[i] == ';' && (!i || s[i - 1] == '\n')) n++; return n; }

template <class L, class M, class S, class T> static void Common(const char *p, L load, M merge, S save, T &sh)
{
    load();
    // unsaved change in the menu + another key by hand
    sh.gain = 0.7f; sh.frameWarp = 1;
    Hand(p, "DisplayPeakNits", "900"); Hand(p, "FrameWarpGuard", "0");
    merge();
    CHECK(fabs(sh.gain - 0.7f) < 1e-4 && sh.frameWarp == 1);
    CHECK(sh.peakNits == 900.0f); CHECK(sh.warpGuard == 0);           // also a setting that is only in the ini
    // the same key changed in both: the file wins
    Hand(p, "Gain", "0.4"); merge(); CHECK(fabs(sh.gain - 0.4f) < 1e-4); CHECK(sh.frameWarp == 1);
    // a hand edit not loaded, then Save of something else: both stay
    Hand(p, "DisplayPeakNits", "1100");
    save(); CHECK(Get(p, "DisplayPeakNits") == "1100"); CHECK(Get(p, "FrameWarp") == "1");
    merge(); CHECK(sh.peakNits == 1100.0f && sh.frameWarp == 1);
    // nothing changed: nothing written
    const std::string before = Read(p); save(); CHECK(Read(p) == before);
    // a key removed from the file: the value in use stays, Save puts it back
    Hand(p, "Gain", nullptr); merge(); CHECK(fabs(sh.gain - 0.4f) < 1e-4); save(); CHECK(atof(Get(p, "Gain").c_str()) > 0.39);
    // an emptied file (an editor in the middle of saving) changes nothing
    const std::string keep = Read(p); Write(p, ""); merge(); CHECK(sh.peakNits == 1100.0f && sh.frameWarp == 1); Write(p, keep); merge();
    // Reload ini drops unsaved changes
    sh.sine = 1; load(); CHECK(sh.sine == 0);
}
int main(int argc, char **argv)
{
    const std::string ex = Read(argv[1]);
    char cwd[MAX_PATH]; GetCurrentDirectoryA(MAX_PATH, cwd);
    const std::string p = std::string(cwd) + "\\test.ini";
    InitializeCriticalSection(&dx::g_cfgLock);
    strcpy(dx::g_iniPath, p.c_str()); vk::g_iniPath = p;
    auto dxFresh = [] { dx::g_iniLoaded = false; for (auto &f : dx::g_fixes) f.note = false; g_log.clear(); };

    printf("-- DX, the example file\n");
    Write(p.c_str(), ex); dxFresh();
    Common(p.c_str(), [] { dx::LoadShared(); }, [] { dx::MergeIni(); }, [] { dx::SaveSettings(dx::g_shared); }, dx::g_shared);
    CHECK(Comments(Read(p.c_str())) == Comments(ex));
    // a session-only tint stays through an edit
    dx::g_shared.warpLayerDebug = 1; Hand(p.c_str(), "Gain", "0.6"); dx::MergeIni(); CHECK(dx::g_shared.warpLayerDebug == 1 && fabs(dx::g_shared.gain - 0.6f) < 1e-4);
    // a new swap chain
    dx::g_shared.gain = 0.33f; dx::LoadSharedOnce(); CHECK(fabs(dx::g_shared.gain - 0.33f) < 1e-4);

    printf("-- DX, a file the add-on makes\n");
    DeleteFileA(p.c_str()); dxFresh(); dx::LoadSharedOnce();
    CHECK(Get(p.c_str(), "DefaultsVersion") == "63"); CHECK(Get(p.c_str(), "AutoReloadIni") == "1");
    dx::g_shared.warpMax = 1.0f; dx::g_shared.virtualStats = 1; dx::SaveSettings(dx::g_shared);
    dxFresh(); dx::LoadSharedOnce(); CHECK(dx::g_shared.warpMax == 1.0f && dx::g_shared.virtualStats == 1);

    printf("-- DX, an old file\n");
    Write(p.c_str(), "[BFI]\r\nReflexAlign=0\r\nFrameWarpMaxAhead=1.000\r\nGameFrameStatistics=1\r\n"); dxFresh(); dx::LoadSharedOnce();
    CHECK(dx::g_shared.reflexAlign == 1 && dx::g_shared.virtualStats == 2); CHECK(dx::g_shared.warpMax == 1.0f);
    CHECK(dx::g_fixes[0].note && dx::g_fixes[1].note);
    dx::IniWriteInt("ReflexAlign", 0); dxFresh(); dx::LoadSharedOnce(); CHECK(dx::g_shared.reflexAlign == 0 && !dx::g_fixes[0].note);
    Write(p.c_str(), "[BFI]\r\nPresenterResize=1\r\n"); dxFresh(); dx::LoadSharedOnce();
    CHECK(!dx::g_fixes[0].note && !dx::g_fixes[1].note && dx::g_shared.selfResize == 1);

    printf("-- Vulkan, the example file\n");
    Write(p.c_str(), ex);
    Common(p.c_str(), [] { vk::LoadShared(); }, [] { vk::MergeIni(); }, [] { vk::SaveSettings(vk::g_shared); }, vk::g_shared);
    CHECK(Comments(Read(p.c_str())) == Comments(ex));
    vk::g_shared.gain = 0.71f; vk::g_shared.presBuffers = 4; vk::SaveKey("PresenterBuffers", "4"); vk::MergeIni();
    CHECK(fabs(vk::g_shared.gain - 0.71f) < 1e-4 && vk::g_shared.presBuffers == 4);

    printf("-- the file watch\n");
    IniSync::Watch w; double t = 1.0;
    CHECK(!w.Changed(p.c_str(), t)); CHECK(!w.Changed(p.c_str(), t += 1));
    Sleep(50); Hand(p.c_str(), "Gain", "0.9");
    CHECK(!w.Changed(p.c_str(), t += 1)); CHECK(w.Changed(p.c_str(), t += 1)); CHECK(!w.Changed(p.c_str(), t += 1));
    printf("%s (%d failed)\n", fails ? "FAILED" : "all passed", fails);
    return fails != 0;
}
