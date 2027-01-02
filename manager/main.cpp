// BFI Presenter Manager -- finds games, installs and updates BFI Presenter (DX add-on and Vulkan layer).
// Copyright (C) 2026 artzox. SPDX-License-Identifier: GPL-3.0-or-later
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <cstdarg>
#include <d3d11.h>
#include <atomic>
#include <mutex>
#include <thread>
#include <set>
#include <functional>
#include "imgui.h"
#include "imgui_internal.h"   // ImGuiItemFlags_MixedValue (tri-state checkbox)
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"
#include "core.h"
#include "nvdrs.h"

using namespace bfi;

// ------------------------------------------------------------------ D3D11 window plumbing

static ID3D11Device *g_dev = nullptr;
static ID3D11DeviceContext *g_ctx = nullptr;
static IDXGISwapChain *g_sc = nullptr;
static ID3D11RenderTargetView *g_rtv = nullptr;
static UINT g_resizeW = 0, g_resizeH = 0;
static float g_dpiScale = 1.0f;
static bool g_dpiChanged = false;
static ULONGLONG g_driveArrived = 0;   // a drive was connected (WM_DEVICECHANGE): rescan shortly after

static void CreateRT()
{
    ID3D11Texture2D *bb = nullptr;
    g_sc->GetBuffer(0, IID_PPV_ARGS(&bb));
    if (bb) { g_dev->CreateRenderTargetView(bb, nullptr, &g_rtv); bb->Release(); }
}
static void CleanupRT() { if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; } }

static bool CreateDevice(HWND hwnd)
{
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    const D3D_FEATURE_LEVEL fl[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    D3D_FEATURE_LEVEL got;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, fl, 2, D3D11_SDK_VERSION,
                                               &sd, &g_sc, &g_dev, &got, &g_ctx);
    if (hr == DXGI_ERROR_UNSUPPORTED)
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, fl, 2, D3D11_SDK_VERSION,
                                           &sd, &g_sc, &g_dev, &got, &g_ctx);
    if (FAILED(hr)) return false;
    CreateRT();
    return true;
}

static void CleanupDevice()
{
    CleanupRT();
    if (g_sc) g_sc->Release();
    if (g_ctx) g_ctx->Release();
    if (g_dev) g_dev->Release();
}

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

static LRESULT WINAPI WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return true;
    switch (msg)
    {
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) { g_resizeW = LOWORD(lp); g_resizeH = HIWORD(lp); }
        return 0;
    case WM_GETMINMAXINFO:
    {
        auto *mm = (MINMAXINFO *)lp;
        mm->ptMinTrackSize.x = (LONG)(900 * g_dpiScale);
        mm->ptMinTrackSize.y = (LONG)(560 * g_dpiScale);
        return 0;
    }
    case WM_DPICHANGED:
    {
        g_dpiScale = HIWORD(wp) / 96.0f;
        g_dpiChanged = true;
        const RECT *r = (const RECT *)lp;
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SYSCOMMAND:
        if ((wp & 0xfff0) == SC_KEYMENU) return 0;
        break;
    case WM_CLOSE:
    {
        WINDOWPLACEMENT wp{ sizeof(wp) };
        if (GetWindowPlacement(hwnd, &wp))
        {
            const RECT &r = wp.rcNormalPosition;   // workspace coordinates: same as screen when the taskbar is at the bottom
            wchar_t b[96];
            swprintf(b, 96, L"%ld,%ld,%ld,%ld,%d", r.left, r.top, r.right, r.bottom, wp.showCmd == SW_SHOWMAXIMIZED ? 1 : 0);
            SaveSetting(L"Window", b);
        }
        break;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    case WM_DEVICECHANGE:
        // A drive was connected (an external disk with a Steam library or a games folder): the main
        // loop rescans a few seconds later, once Windows has mounted it.
        if (wp == 0x8000 /* DBT_DEVICEARRIVAL */ && lp && ((const DWORD *)lp)[1] == 2 /* DBT_DEVTYP_VOLUME */)
            g_driveArrived = GetTickCount64();
        return TRUE;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ------------------------------------------------------------------ app state

struct App {
    std::vector<Game> games;
    int sel = -1;                      // the game shown in the detail pane (and the Shift-range anchor)
    std::set<std::wstring> picked;     // ticked games, by install folder
    Source src;
    VulkanLayerState vk;
    ScanOptions opt;
    LibraryInfo libs;

    // background work
    std::mutex lock;
    std::thread worker;
    bool bkDone = false;                 // backups deleted by the worker: how much was freed
    unsigned long long bkFreed = 0;
    std::atomic<bool> busy{ false };
    std::string busyText;              // guarded by lock
    bool scanDone = false;             // guarded by lock
    int  vrSkipped = 0;                // guarded by lock: VR-only games left out by the last fresh scan
    std::vector<Game> scanned;         // guarded by lock
    std::string scanErr;               // guarded by lock
    bool lastFresh = false;
    bool releaseDone = false;          // guarded by lock
    Source fetched;                    // guarded by lock
    std::string remoteTag, remoteErr;  // guarded by lock
    RemoteRelease remote;              // guarded by lock: the last release seen on GitHub (for the Manager update)
    bool mgrDone = false;              // guarded by lock: a Manager update finished
    std::string mgrErr;                // guarded by lock
    bool restart = false;              // start the updated Manager and quit
    bool toolsDone = false;            // guarded by lock: a tools download finished
    int  toolsWhich = 0;               // 1 motion test, 2 log analyzer, 3 settings guide, 4 test game
    std::string toolsErr, toolsNote;   // guarded by lock
    Game toolsGame;                    // guarded by lock: the motion test or test game, detected
    std::wstring toolsPdf;             // guarded by lock: the settings guide to open
    std::string toolsVer = "?";        // the tools here ("?" = not read yet, "" = none)

    // UI
    char search[128] = {};
    bool onlyRelevant = false;
    bool onlyTested = false;           // only games in the tested-games list (ours or users' reports)
    int  colToggle = -1;               // Columns menu: a column to show or hide, applied inside the table
    bool colReset = false;             // Columns menu: back to the default order, widths and columns
    bool colShown[16] = {};            // which columns the table showed last frame (for the menu's ticks)
    std::string msg;
    bool msgErr = false;
    bool removeIni = false;
    bool showLibraries = false;        // open the Libraries dialog this frame
    std::string latestTag;             // newest tag seen on GitHub this session
    bool scannedOnce = false, checkedOnce = false;   // GitHub is checked once, after the first scan

    // NVIDIA profiles
    bool nvOk = false;
    bool needAdmin = false;            // last NVIDIA change needs administrator rights
    // ReShade versions and downloads
    std::vector<std::string> rsVersions;   // guarded by lock while the worker fills it
    std::string rsVersion;                 // the version chosen in the UI
    bool rsDone = false;                   // guarded by lock: a download finished
    std::string rsErr, rsPendingVer;       // guarded by lock
    std::vector<std::wstring> rsPending;   // games to install ReShade in after the download
    // REFramework (RE Engine games): the latest nightly, downloaded by the worker, then installed in refPending
    bool refDone = false;                  // guarded by lock
    std::string refErr, refTag;            // guarded by lock
    std::vector<std::wstring> refPending;
    // CRT-Standalone / Film-Standalone: downloaded by the worker, then fxThen goes on with the install
    bool fxDone = false;                   // guarded by lock
    std::string fxErr;                     // guarded by lock
    std::function<void(const std::string &)> fxThen;   // gets the download's error text, or ""
    // install question (NVIDIA settings, shaders)
    std::vector<std::wstring> instPending;
    bool openInstall = false;
    // online / anti-cheat warning before installing
    std::vector<std::wstring> riskAll;     // the games the action was for
    int riskKind = 0;                      // 0 BFI Presenter, 1 ReShade
    std::string riskVer;                   // ReShade version
    bool openRisk = false;

    // the motion test or test game started from the Tools row: its message is cleared when it closes
    HANDLE motionProc = nullptr;
    std::string motionMsg;
    // a message that goes away by itself (the log analyzer's: the browser tab can't be watched)
    std::string tempMsg;
    ULONGLONG tempMsgUntil = 0;

    void SetMsg(const std::string &m, bool err) { msg = m; msgErr = err; needAdmin = false; }
};

static App g_app;
static void RestartAsAdmin();
static std::string VkMachineElevated(bool add, const std::wstring &dir);
static std::string GrantPriorityElevated(const std::wstring &sid, bool remove = false);

// ------------------------------------------------------------------ batch jobs
// Installs, updates and removes over many games run a few per frame, so the window keeps drawing (a progress
// dialog with the current game) instead of freezing until the last one is done.
struct Job {
    bool active = false, cancel = false;
    std::string title;
    std::vector<std::wstring> roots;
    size_t next = 0;
    int ok = 0, fail = 0, nvFail = 0, fxOk = 0, fxFail = 0;
    std::string firstErr, nvErr, note, current;
    std::function<std::string(Game &, Job &)> fn;      // "" = done, else the error
    std::function<void(Job &)> finish;                 // after the last game (or Cancel)
    double started = 0.0;
};
static Job g_job;

static double NowSec() { return GetTickCount64() / 1000.0; }

static void StartJob(const std::string &title, std::vector<std::wstring> roots,
                     std::function<std::string(Game &, Job &)> fn, std::function<void(Job &)> finish)
{
    g_job = Job();
    g_job.active = true;
    g_job.title = title;
    g_job.roots = std::move(roots);
    g_job.fn = std::move(fn);
    g_job.finish = std::move(finish);
    g_job.started = NowSec();
}

// Runs games for up to ~40 ms per frame.
static void StepJob()
{
    if (!g_job.active) return;
    double t0 = NowSec();
    while (g_job.next < g_job.roots.size() && !g_job.cancel)
    {
        const std::wstring &root = g_job.roots[g_job.next++];
        for (auto &g : g_app.games)
            if (g.root == root)
            {
                g_job.current = g.name;
                std::string e = g_job.fn(g, g_job);
                if (e.empty()) g_job.ok++;
                else { g_job.fail++; if (g_job.firstErr.empty()) g_job.firstErr = g.name + ": " + e; }
                break;
            }
        if (NowSec() - t0 > 0.04) return;
    }
    g_job.active = false;
    if (g_job.finish) g_job.finish(g_job);
}

static void DrawJob()
{
    // only for jobs that take a moment; a single quick install shows no dialog
    if (!g_job.active)
    {
        if (ImGui::IsPopupOpen("Working##job") && ImGui::BeginPopupModal("Working##job", nullptr, ImGuiWindowFlags_NoTitleBar))
        {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        return;
    }
    if (g_job.roots.size() < 2 && NowSec() - g_job.started < 0.3) return;
    if (!ImGui::IsPopupOpen("Working##job")) ImGui::OpenPopup("Working##job");
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 28, 0), ImGuiCond_Always);
    if (!ImGui::BeginPopupModal("Working##job", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove))
        return;
    size_t n = g_job.roots.size(), done = std::min(g_job.next, n);
    ImGui::TextUnformatted(g_job.title.c_str());
    char ov[64];
    snprintf(ov, sizeof(ov), "%zu of %zu", done, n);
    ImGui::ProgressBar(n ? (float)done / (float)n : 1.0f, ImVec2(-1, 0), ov);
    ImGui::TextDisabled("%s", g_job.current.c_str());
    ImGui::BeginDisabled(g_job.cancel);
    if (ImGui::Button(g_job.cancel ? "Stopping..." : "Stop")) g_job.cancel = true;
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("Stop finishes the current game; games already done stay done (Undo last change per game).");
    ImGui::PopTextWrapPos();
    ImGui::EndPopup();
}

static std::string JobSummary(const Job &j, const std::string &verb)
{
    std::string m = verb + " " + std::to_string(j.ok) + (j.ok == 1 ? " game" : " games");
    if (j.cancel && j.next < j.roots.size()) m += " (stopped, " + std::to_string(j.roots.size() - j.next) + " not done)";
    if (j.fail) m += ", failed " + std::to_string(j.fail) + ". " + j.firstErr;
    else m += ".";
    return m;
}
static void ReShadeVersionCombo(float width);

static void JoinWorker()
{
    if (g_app.worker.joinable()) g_app.worker.join();
}

static void NvFill(std::vector<Game> &games)
{
    if (!NvAvailable()) return;
    std::vector<std::wstring> names;
    for (auto &g : games) names.push_back(g.exe);
    std::vector<NvState> st;
    if (!NvRead(names, st).empty()) return;
    for (size_t i = 0; i < games.size(); i++)
    {
        Game &g = games[i];
        g.nvKnown = st[i].known;
        g.nvProfile = st[i].profile;
        g.nvVrr = st[i].vrr; g.nvVrrOwn = st[i].vrrOwn;
        g.nvVsync = st[i].vsync; g.nvVsyncOwn = st[i].vsyncOwn;
        g.nvGl = st[i].glPresent; g.nvGlOwn = st[i].glPresentOwn;
        g.nvPower = st[i].power; g.nvPowerOwn = st[i].powerOwn;
    }
}

static void NvFillOne(Game &g)
{
    std::vector<Game> one{ g };
    NvFill(one);
    g.nvKnown = one[0].nvKnown; g.nvProfile = one[0].nvProfile;
    g.nvVrr = one[0].nvVrr; g.nvVrrOwn = one[0].nvVrrOwn;
    g.nvVsync = one[0].nvVsync; g.nvVsyncOwn = one[0].nvVsyncOwn;
    g.nvGl = one[0].nvGl; g.nvGlOwn = one[0].nvGlOwn;
    g.nvPower = one[0].nvPower; g.nvPowerOwn = one[0].nvPowerOwn;
}

static std::wstring ExeName(const Game &g) { return g.exe.substr(g.exe.find_last_of(L'\\') + 1); }

// vrr / vsync: -2 leave, -1 use global, else the value. Returns "" or the error (needAdmin set when that's the cause).
static std::string NvSet(Game &g, long long vrr, long long vsync, long long gl = -2, long long power = -2)
{
    std::string e = NvWrite(g.exe, W(g.name), vrr, vsync, gl, power);
    NvFillOne(g);
    return e;
}

static void SetBusy(const std::string &t)
{
    std::lock_guard<std::mutex> l(g_app.lock);
    g_app.busyText = t;
}

// fresh: search the libraries again; otherwise re-check the saved list (exe facts are cached).
static void StartScan(bool fresh)
{
    if (g_app.busy) return;
    JoinWorker();
    g_app.busy = true;
    g_app.lastFresh = fresh;
    SetBusy(fresh ? "Scanning game libraries..." : "Checking games...");
    ScanOptions opt = g_app.opt;
    std::vector<Game> current = g_app.games;
    g_app.worker = std::thread([opt, fresh, current]() mutable {
        std::vector<Game> games;
        int vrSkipped = 0;
        if (fresh) games = FindGames(opt, SetBusy, &vrSkipped);
        else { games = std::move(current); DetectAll(games, SetBusy); }
        std::string err;
        if (LoadSetting(L"PCGamingWiki", L"1") == L"1")
        {
            err = FetchPcgw(games, SetBusy);
            std::string me = FetchHdrMods(SetBusy);
            if (!me.empty()) err += (err.empty() ? "" : "\n") + me;
            DetectAll(games, SetBusy);
        }
        SaveGameList(games);
        NvFill(games);
        std::vector<std::string> rsv;
        {
            std::lock_guard<std::mutex> l(g_app.lock);
            rsv = g_app.rsVersions;
        }
        if (rsv.empty()) { SetBusy("Getting the list of ReShade versions..."); FetchReShadeVersions(rsv); }
        auto vk = DetectVulkanLayer();
        std::lock_guard<std::mutex> l(g_app.lock);
        if (!rsv.empty()) g_app.rsVersions = rsv;
        g_app.scanned = std::move(games);
        g_app.vk = vk;
        g_app.scanErr = err;
        g_app.vrSkipped = vrSkipped;
        g_app.scanDone = true;
        g_app.busy = false;
    });
}

static void StartReShade(const std::string &ver, const std::vector<std::wstring> &roots)
{
    if (g_app.busy || ver.empty()) return;
    JoinWorker();
    g_app.busy = true;
    g_app.rsPending = roots;
    SetBusy("Getting ReShade " + ver + "...");
    g_app.worker = std::thread([ver] {
        std::string e = EnsureReShade(ver, SetBusy);
        std::lock_guard<std::mutex> l(g_app.lock);
        g_app.rsErr = e;
        g_app.rsPendingVer = ver;
        g_app.rsDone = true;
        g_app.busy = false;
    });
}

static std::string SizeText(unsigned long long b)
{
    char t[32];
    if (b >= 1000000000ull) snprintf(t, sizeof(t), "%.1f GB", b / 1e9);
    else snprintf(t, sizeof(t), b && b < 1000000ull ? "under 1 MB" : "%.0f MB", b / 1e6);
    return t;
}

// all: every backup; else those beyond the number kept per game.
static void StartDeleteBackups(bool all, int keep)
{
    if (g_app.busy) return;
    JoinWorker();
    g_app.busy = true;
    SetBusy("Deleting backups...");
    g_app.worker = std::thread([all, keep] {
        const unsigned long long f = all ? DeleteAllBackups() : DeleteOldBackups(keep);
        std::lock_guard<std::mutex> l(g_app.lock);
        g_app.bkFreed = f;
        g_app.bkDone = true;
        g_app.busy = false;
    });
}

static void StartREFramework(const std::vector<std::wstring> &roots)
{
    if (g_app.busy) return;
    JoinWorker();
    g_app.busy = true;
    g_app.refPending = roots;
    SetBusy("Getting the latest REFramework nightly...");
    g_app.worker = std::thread([] {
        std::string tag, e = EnsureREFramework(&tag, SetBusy);
        std::lock_guard<std::mutex> l(g_app.lock);
        g_app.refErr = e;
        g_app.refTag = tag;
        g_app.refDone = true;
        g_app.busy = false;
    });
}

static void StartEffects(int mask, std::function<void(const std::string &)> then)
{
    if (g_app.busy) return;
    JoinWorker();
    g_app.busy = true;
    g_app.fxThen = std::move(then);
    SetBusy("Getting the shaders...");
    g_app.worker = std::thread([mask] {
        std::string e = EnsureEffects(mask, SetBusy);
        std::lock_guard<std::mutex> l(g_app.lock);
        g_app.fxErr = e;
        g_app.fxDone = true;
        g_app.busy = false;
    });
}

// getRelease false: only look (a folder picked by hand stays in use; a new Manager is still offered).
static void StartFetch(bool getRelease = true)
{
    if (g_app.busy) return;
    JoinWorker();
    g_app.busy = true;
    { std::lock_guard<std::mutex> l(g_app.lock); g_app.busyText = "Checking GitHub for the latest release..."; }
    std::string have = g_app.src.dxVersion;
    g_app.worker = std::thread([have, getRelease] {
        RemoteRelease rr = FetchLatestRelease();
        Source s;
        std::string err = getRelease ? rr.error : std::string();
        if (rr.ok && getRelease)
        {
            std::string tagV = rr.tag;
            // "v1.0.4", "v.1.0.4", "1.0.4": skip everything before the first digit
            while (!tagV.empty() && !isdigit((unsigned char)tagV[0])) tagV.erase(0, 1);
            Source cached = CachedRelease();
            // the cached copy counts only with every part the release has (a release whose DX zip wasn't found left a
            // Vulkan-only copy, and it was used ever after)
            if (cached.ok() && (rr.dxUrl.empty() || !cached.dxVersion.empty()) && (rr.vkUrl.empty() || !cached.vkVersion.empty()) && CompareVersions(cached.dxVersion.empty() ? cached.vkVersion : cached.dxVersion, tagV) >= 0)
                s = cached;
            else
                err = DownloadRelease(rr, s, [](const std::string &p) {
                    std::lock_guard<std::mutex> l(g_app.lock);
                    g_app.busyText = p;
                });
        }
        CheckEffectVersions();
        std::lock_guard<std::mutex> l(g_app.lock);
        g_app.fetched = s;
        g_app.remoteTag = rr.tag;
        g_app.remote = rr;
        g_app.remoteErr = err;
        g_app.releaseDone = true;
        g_app.busy = false;
    });
}

static bool ManagerUpdateAvailable()
{
    std::lock_guard<std::mutex> l(g_app.lock);
    return !g_app.remote.mgrUrl.empty() && !g_app.remote.mgrVersion.empty() &&
           CompareVersions(g_app.remote.mgrVersion, MANAGER_VERSION) > 0;
}

static void StartManagerUpdate()
{
    if (g_app.busy) return;
    JoinWorker();
    g_app.busy = true;
    RemoteRelease rr;
    {
        std::lock_guard<std::mutex> l(g_app.lock);
        rr = g_app.remote;
        g_app.busyText = "Updating the Manager to " + rr.mgrVersion + "...";
    }
    g_app.worker = std::thread([rr] {
        std::string e = UpdateManagerExe(rr, SetBusy);
        std::lock_guard<std::mutex> l(g_app.lock);
        g_app.mgrErr = e;
        g_app.mgrDone = true;
        g_app.busy = false;
    });
}

// Motion test / test game / log analyzer: downloaded (or updated) on first use from the newest release with a tools zip.
static void StartTool(int which)
{
    if (g_app.busy) return;
    JoinWorker();
    g_app.busy = true;
    RemoteRelease rr;
    {
        std::lock_guard<std::mutex> l(g_app.lock);
        rr = g_app.remote;
        g_app.busyText = which == 1 ? "Getting the motion test..." : which == 2 ? "Getting the log analyzer..." : which == 4 ? "Getting the test game..." : "Getting the settings guide...";
    }
    g_app.worker = std::thread([rr, which] {
        std::string note;
        std::wstring pdf;
        std::string e = which == 3 ? EnsureGuide(SetBusy, &pdf, &note) : EnsureTools(rr, SetBusy, &note);
        Game g;
        if (e.empty() && (which == 1 || which == 4)) g = ToolGame(which == 4);
        std::lock_guard<std::mutex> l(g_app.lock);
        g_app.toolsErr = e;
        g_app.toolsNote = note;
        g_app.toolsWhich = which;
        g_app.toolsGame = g;
        g_app.toolsPdf = pdf;
        g_app.toolsDone = true;
        g_app.busy = false;
    });
}

static void PollWorker()
{
    std::lock_guard<std::mutex> l(g_app.lock);
    if (g_app.scanDone)
    {
        g_app.scanDone = false;
        std::wstring selRoot = (g_app.sel >= 0 && g_app.sel < (int)g_app.games.size()) ? g_app.games[g_app.sel].root : L"";
        g_app.games = std::move(g_app.scanned);
        g_app.sel = -1;
        for (int i = 0; i < (int)g_app.games.size(); i++)
            if (g_app.games[i].root == selRoot) g_app.sel = i;
        const int vr = g_app.lastFresh ? g_app.vrSkipped : 0;
        g_app.SetMsg((g_app.lastFresh ? "Found " : "Checked ") + std::to_string(g_app.games.size()) + " games." +
                     (vr ? " " + std::to_string(vr) + " VR-only game" + (vr > 1 ? "s" : "") + " left out." : "") +
                     (g_app.scanErr.empty() ? "" : " (" + g_app.scanErr + ")"), false);
        g_app.scannedOnce = true;
    }
    if (g_app.rsDone)
    {
        g_app.rsDone = false;
        if (!g_app.rsErr.empty()) g_app.SetMsg(g_app.rsErr, true);
        else
        {
            std::string ver = g_app.rsPendingVer;
            StartJob("Installing ReShade " + ver + " in " + std::to_string(g_app.rsPending.size()) + " games...", g_app.rsPending,
                     [ver](Game &g, Job &j) {
                         std::string n, e = InstallReShade(g, ver, &n);
                         if (!n.empty()) j.note = n;
                         return e;
                     },
                     [ver](Job &j) {
                         g_app.SetMsg("ReShade " + ver + ": " + JobSummary(j, "installed in") + (j.note.empty() ? "" : " " + j.note), j.fail != 0);
                     });
        }
        g_app.rsPending.clear();
    }
    if (g_app.fxDone)
    {
        g_app.fxDone = false;
        auto then = std::move(g_app.fxThen);
        g_app.fxThen = nullptr;
        if (then) then(g_app.fxErr);
    }
    if (g_app.refDone)
    {
        g_app.refDone = false;
        if (!g_app.refErr.empty()) g_app.SetMsg(g_app.refErr, true);
        else
        {
            std::string tag = g_app.refTag;
            StartJob("Installing REFramework " + tag + "...", g_app.refPending,
                     [tag](Game &g, Job &) { return InstallREFramework(g, tag); },
                     [tag](Job &j) { g_app.SetMsg("REFramework " + tag + ": " + JobSummary(j, "installed in"), j.fail != 0); });
        }
        g_app.refPending.clear();
    }
    if (g_app.tempMsgUntil && GetTickCount64() >= g_app.tempMsgUntil)
    {
        if (g_app.msg == g_app.tempMsg) g_app.SetMsg("", false);
        g_app.tempMsg.clear();
        g_app.tempMsgUntil = 0;
    }
    // The motion test or test game closed: its instructions no longer apply (a newer message stays).
    if (g_app.motionProc && WaitForSingleObject(g_app.motionProc, 0) == WAIT_OBJECT_0)
    {
        CloseHandle(g_app.motionProc);
        g_app.motionProc = nullptr;
        if (g_app.msg == g_app.motionMsg) g_app.SetMsg("", false);
        g_app.motionMsg.clear();
    }
    if (g_app.toolsDone)
    {
        g_app.toolsDone = false;
        g_app.toolsVer = "?";
        if (!g_app.toolsErr.empty()) g_app.SetMsg(g_app.toolsErr, true);
        else if (g_app.toolsWhich == 3)
        {
            if ((INT_PTR)ShellExecuteW(nullptr, L"open", g_app.toolsPdf.c_str(), nullptr, nullptr, SW_SHOWNORMAL) > 32)
                g_app.SetMsg((g_app.toolsNote.empty() ? "" : g_app.toolsNote + " ") + "Settings guide opened.", false);
            else g_app.SetMsg("Couldn't open the settings guide: no PDF viewer is set up? It is at " + U8(g_app.toolsPdf) + ".", true);
            g_app.tempMsg = g_app.msg;
            g_app.tempMsgUntil = GetTickCount64() + 15000;
        }
        else if (g_app.toolsWhich == 2)
        {
            ShellExecuteW(nullptr, L"open", LogAnalyzerHtml().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            g_app.SetMsg((g_app.toolsNote.empty() ? "" : g_app.toolsNote + " ") +
                         "Log analyzer opened in your browser: drop a session's CSV files and ReShade.log on it.", false);
            g_app.tempMsg = g_app.msg;
            g_app.tempMsgUntil = GetTickCount64() + 15000;
        }
        else if (!g_app.toolsGame.root.empty())
        {
            // In the game list like a game, so ReShade and BFI Presenter install there the usual way.
            const bool tg = g_app.toolsWhich == 4;
            const Game &mt = g_app.toolsGame;
            int at = -1;
            for (int i = 0; i < (int)g_app.games.size(); i++)
                if (Lower(g_app.games[i].root) == Lower(mt.root)) { g_app.games[i] = mt; at = i; }
            if (at < 0) { g_app.games.push_back(mt); at = (int)g_app.games.size() - 1; SaveGameList(g_app.games); }
            const Game &g = g_app.games[at];
            if (!g.reshade || g.addonVersion.empty())
            {
                g_app.sel = at;
                g_app.SetMsg((g_app.toolsNote.empty() ? "" : g_app.toolsNote + " ") +
                             mt.name + " is in the game list (selected): install ReShade and BFI Presenter for it there, "
                             "then click " + (tg ? "Test game" : "Motion test") + " again.", false);
            }
            else
            {
                const std::wstring exe = tg ? TestGameExe() : MotionTestExe(), dir = tg ? TestGameDir() : MotionTestDir();
                SHELLEXECUTEINFOW se = { sizeof(se) };
                se.fMask = SEE_MASK_NOCLOSEPROCESS;
                se.lpVerb = L"open";
                se.lpFile = exe.c_str();
                se.lpDirectory = dir.c_str();
                se.nShow = SW_SHOWNORMAL;
                if (ShellExecuteExW(&se))
                {
                    if (g_app.motionProc) CloseHandle(g_app.motionProc);
                    g_app.motionProc = se.hProcess;
                    g_app.SetMsg((g_app.toolsNote.empty() ? "" : g_app.toolsNote + " ") +
                                 (tg ? "Test game started: F1 shows its keys, F for borderless fullscreen, P runs the cap test."
                                     : "Motion test started: F for borderless fullscreen, the presenter's settings in the ReShade overlay."), false);
                    g_app.motionMsg = g_app.msg;
                }
                else g_app.SetMsg((tg ? "The test game" : "The motion test") + std::string(" didn't start (error ") + std::to_string(GetLastError()) + ").", true);
            }
        }
        else g_app.SetMsg(g_app.toolsWhich == 4 ? "The test game isn't in the newest tools on GitHub yet (v" + CachedToolsVersion() + "): it comes with the next ones."
                                                : std::string("The motion test isn't in the tools that were downloaded."), true);
    }
    if (g_app.mgrDone)
    {
        g_app.mgrDone = false;
        if (!g_app.mgrErr.empty()) g_app.SetMsg(g_app.mgrErr, true);
        else g_app.restart = true;
    }
    if (g_app.releaseDone)
    {
        g_app.releaseDone = false;
        if (!g_app.remoteErr.empty()) g_app.SetMsg(g_app.remoteErr, true);
        else if (g_app.fetched.ok())
        {
            g_app.src = g_app.fetched;
            g_app.latestTag = g_app.remoteTag;
            SaveSetting(L"Source", L"");
            g_app.SetMsg("Latest release: " + g_app.remoteTag + ".", false);
        }
    }
}

// ------------------------------------------------------------------ helpers

static std::wstring PickFolder(HWND owner, const wchar_t *title)
{
    std::wstring out;
    IFileOpenDialog *d = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d))))
    {
        DWORD o = 0;
        d->GetOptions(&o);
        d->SetOptions(o | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        d->SetTitle(title);
        if (SUCCEEDED(d->Show(owner)))
        {
            IShellItem *it = nullptr;
            if (SUCCEEDED(d->GetResult(&it)))
            {
                wchar_t *p = nullptr;
                if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) { out = p; CoTaskMemFree(p); }
                it->Release();
            }
        }
        d->Release();
    }
    return out;
}

enum class St { NoExe, Unsupported, NeedsReShade, NotInstalled, WrongBits, Update, Installed, LayerMissing };

static St StatusOf(const Game &g)
{
    if (g.exe.empty()) return St::NoExe;
    if (g.route == Route::Unsupported) return St::Unsupported;
    if (g.route == Route::Vulkan)
    {
        if (!g.ini) return St::NotInstalled;
        if (!g_app.vk.installed) return St::LayerMissing;
        if (!g_app.src.vkVersion.empty() && CompareVersions(g_app.vk.version, g_app.src.vkVersion) < 0) return St::Update;
        return St::Installed;
    }
    if (g.route == Route::Shader)
    {
        if (!g.reshade) return St::NeedsReShade;
        if (g.shaderPath.empty() || !g.shaderOn) return St::NotInstalled;
        if (!g_app.src.shaderVersion.empty() && CompareVersions(g.shaderVersion, g_app.src.shaderVersion) < 0) return St::Update;
        return St::Installed;
    }
    if (g.addonWrongBits) return St::WrongBits;
    if (!g.addonPath.empty())
    {
        if (!g_app.src.dxVersion.empty() && CompareVersions(g.addonVersion, g_app.src.dxVersion) < 0) return St::Update;
        return St::Installed;
    }
    if (!g.reshade) return St::NeedsReShade;
    return St::NotInstalled;
}

static const ImVec4 kGreen(0.40f, 0.85f, 0.45f, 1), kYellow(0.95f, 0.80f, 0.30f, 1), kOrange(0.95f, 0.60f, 0.30f, 1),
                    kRed(0.95f, 0.40f, 0.40f, 1), kGrey(0.55f, 0.55f, 0.58f, 1), kText(0.90f, 0.90f, 0.92f, 1),
                    kAccent(0.35f, 0.62f, 0.95f, 1);

static void StatusText(const Game &g)
{
    switch (StatusOf(g))
    {
    case St::NoExe:        ImGui::TextColored(kGrey, "No game .exe"); break;
    case St::Unsupported:  ImGui::TextColored(kGrey, "Not supported"); break;
    case St::NeedsReShade: ImGui::TextColored(kOrange, "Needs ReShade"); break;
    case St::NotInstalled: ImGui::TextColored(kText, "Ready to install"); break;
    case St::WrongBits:    ImGui::TextColored(kRed, "Wrong add-on"); break;
    case St::Update:       ImGui::TextColored(kYellow, "Update available"); break;
    case St::LayerMissing: ImGui::TextColored(kOrange, "Vulkan layer missing"); break;
    case St::Installed:    ImGui::TextColored(kGreen, "Installed"); break;
    }
}

static bool Relevant(const Game &g)
{
    return g.reshade || !g.addonPath.empty() || g.ini || !g.tested.empty();
}

// The tested-games list in a word: "yes" (tested here), "no FG" / "no mod" (working with something off), "user"
// (reported working by a user), "" (not in the list). Rank for sorting: tested first.
static const char *TestedShort(const Game &g, int *rank = nullptr, ImVec4 *col = nullptr)
{
    const std::string &t = g.tested;
    const char *w = ""; int r = 9; ImVec4 c = kGrey;
    if (t.rfind("Reported working", 0) == 0) { w = "user"; r = 2; c = kAccent; }
    else if (t.rfind("Working without", 0) == 0) { w = "partly"; r = 1; c = kText; }
    else if (t.rfind("Working", 0) == 0) { w = "yes"; r = 0; c = kGreen; }
    else if (!t.empty()) { w = "partly"; r = 1; c = kText; }
    if (rank) *rank = r;
    if (col) *col = c;
    return w;
}

static bool Matches(const Game &g, const char *q)
{
    if (!q[0]) return true;
    std::string a = g.name, b = q;
    for (auto &c : a) c = (char)tolower((unsigned char)c);
    for (auto &c : b) c = (char)tolower((unsigned char)c);
    return a.find(b) != std::string::npos;
}

// SameLine() if a widget of width w still fits on this line, else start a new line.
static void SameLineIfFits(float w)
{
    float right = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + w;
    if (right <= ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x) ImGui::SameLine();
}

static float ButtonW(const char *label)
{
    return ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2;
}

static void Tooltip(const char *t)
{
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32);
        ImGui::TextUnformatted(t);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

static void BackupsRow()
{
    static BackupTotals tot;
    static unsigned gen = 0;
    static int keep = BackupsToKeep(), counted = -1;
    {
        bool done = false;
        unsigned long long f = 0;
        { std::lock_guard<std::mutex> l(g_app.lock); std::swap(done, g_app.bkDone); f = g_app.bkFreed; }
        if (done) g_app.SetMsg("Backups deleted: " + SizeText(f) + " freed.", false);
    }
    if (!g_app.busy && !g_job.active && (gen != g_backupGen.load() || counted != keep))
    {
        gen = g_backupGen.load(); counted = keep;
        tot = CountBackups(keep);
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(kGrey, "Backups");
    ImGui::SameLine(ImGui::CalcTextSize("Vulkan layer").x + ImGui::GetFontSize() * 1.5f);
    ImGui::Text("%s, %d backup%s", tot.count ? SizeText(tot.bytes).c_str() : "none", tot.count, tot.count == 1 ? "" : "s");
    Tooltip("Every file the Manager replaces or removes in a game is copied first, so Undo last change can put it back. "
            "They are kept in %LOCALAPPDATA%\\BFIPresenter\\backups.");
    ImGui::SameLine();
    ImGui::BeginDisabled(g_app.busy || g_job.active);
    ImGui::SetNextItemWidth(ImGui::CalcTextSize("Keep last 20").x + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f);
    static const int kKeep[] = { 1, 2, 3, 5, 10, 20, 0 };
    char cur[24];
    if (keep) snprintf(cur, sizeof(cur), "Keep last %d", keep); else snprintf(cur, sizeof(cur), "Keep all");
    if (ImGui::BeginCombo("##keepbackups", cur))
    {
        for (int k : kKeep)
        {
            char t[24];
            if (k) snprintf(t, sizeof(t), "Keep last %d", k); else snprintf(t, sizeof(t), "Keep all");
            if (ImGui::Selectable(t, k == keep)) { keep = k; SaveSetting(L"BackupsToKeep", std::to_wstring(k)); }
        }
        ImGui::EndCombo();
    }
    Tooltip("How many changes back each game can be undone. When a change to a game goes through, that game's older backups "
            "are deleted. Updating the add-on, its shader or ReShade are separate changes. Choosing a number deletes nothing "
            "by itself: use Delete old.");
    ImGui::SameLine();
    ImGui::BeginDisabled(tot.oldCount == 0);
    if (ImGui::Button("Delete old")) StartDeleteBackups(false, keep);
    ImGui::EndDisabled();
    if (tot.oldCount) Tooltip(("Deletes " + std::to_string(tot.oldCount) + " backups beyond the last " + std::to_string(keep) + " of each game (" +
                               SizeText(tot.oldBytes) + ").").c_str());
    ImGui::SameLine();
    ImGui::BeginDisabled(tot.count == 0);
    if (ImGui::Button("Delete all...")) ImGui::OpenPopup("Delete all backups");
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (ImGui::BeginPopupModal("Delete all backups", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
    {
        ImGui::Text("Delete all %d backups (%s)?", tot.count, SizeText(tot.bytes).c_str());
        ImGui::TextColored(kGrey, "Undo last change won't be possible for changes made until now. The games themselves aren't touched.");
        if (ImGui::Button("Delete all")) { ImGui::CloseCurrentPopup(); StartDeleteBackups(true, 0); }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

static std::string CapFirst(std::string t) { if (!t.empty()) t[0] = (char)toupper((unsigned char)t[0]); return t; }
static void WarnWrapped(const char *fmt, ...)
{
    char b[1024];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof(b), fmt, a);
    va_end(a);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.60f, 0.30f, 1));
    ImGui::TextWrapped("%s", b);
    ImGui::PopStyleColor();
}

static void DoAction(const std::string &what, const std::string &err)
{
    if (err.empty()) g_app.SetMsg(what, false);
    else g_app.SetMsg(err, true);
    g_app.vk = DetectVulkanLayer();
}


// ------------------------------------------------------------------ What's new
// From the release's CHANGELOG.md (in the downloaded DX and Vulkan folders): the entries for the part being updated,
// newer than the installed version. Shown before an update (Update / Cancel), on "What's new" buttons, and after.
struct Notes { std::string title; std::vector<ChangeItem> items; };
static Notes g_notes;                          // shown in the What's new window
static std::function<void()> g_notesAction;    // the update to run after reading it (empty: only showing)
static std::function<void()> g_runAfter;       // run outside the popup (it may open another one)
static std::string g_notesVerb;
static bool g_openNotes = false;
static Notes g_lastNotes;                      // the last update's changes, for the button next to its message
static bool g_lastNotesPending = false;
static std::string g_lastNotesFor;             // the message that button belongs to
static std::string g_lastNotesOld;             // the message before the update (the next different one is its result)

static std::wstring ChangelogPath()
{
    for (const std::wstring &d : { g_app.src.dxDir, g_app.src.vkDir })
    {
        if (d.empty()) continue;
        std::wstring p = d + L"\\CHANGELOG.md";
        if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) return p;
    }
    return L"";
}

// part: the label in front of each version when several parts are listed together ("" = only "v1.0.24").
static std::vector<ChangeItem> NotesFor(const char *tag, const std::string &from, const std::string &to, const char *part = "")
{
    std::wstring p = ChangelogPath();
    std::vector<ChangeItem> v = p.empty() ? std::vector<ChangeItem>{} : WhatsNew(p, tag, from, to);
    for (auto &it : v) it.version = std::string(part) + (part[0] ? " v" : "v") + it.version;
    return v;
}

static void ConfirmUpdate(const std::string &title, std::vector<ChangeItem> items, const std::string &verb, std::function<void()> action)
{
    Notes n{ title, std::move(items) };
    if (n.items.empty() || LoadSetting(L"WhatsNewBeforeUpdate", L"1") != L"1")
    {
        if (!n.items.empty()) { g_lastNotes = n; g_lastNotesPending = true; g_lastNotesOld = g_app.msg; }
        action();
        return;
    }
    g_notes = std::move(n);
    g_notesAction = std::move(action);
    g_notesVerb = verb;
    g_openNotes = true;
}

static void ShowNotes(const std::string &title, std::vector<ChangeItem> items)
{
    g_notes = Notes{ title, std::move(items) };
    g_notesAction = nullptr;
    g_openNotes = true;
}

static void DrawNotesList(const Notes &n, float h)
{
    static std::set<std::string> opened;
    ImGui::BeginChild("##noteslist", ImVec2(0, h), ImGuiChildFlags_Borders);
    std::string lastV;
    int id = 0;
    for (auto &it : n.items)
    {
        if (it.version != lastV)
        {
            if (!lastV.empty()) ImGui::Spacing();
            ImGui::TextColored(kAccent, "%s", it.version.c_str());
            lastV = it.version;
        }
        ImGui::PushID(id++);
        const std::string key = it.version + "|" + it.title;
        const bool canOpen = !it.text.empty();
        bool isOpen = canOpen && opened.count(key);
        if (canOpen)
        {
            if (ImGui::ArrowButton("##more", isOpen ? ImGuiDir_Down : ImGuiDir_Right))
            {
                if (isOpen) opened.erase(key); else opened.insert(key);
                isOpen = !isOpen;
            }
        }
        else ImGui::Dummy(ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight()));
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextWrapped("%s", it.title.c_str());
        if (canOpen && ImGui::IsItemClicked())
        {
            if (isOpen) opened.erase(key); else opened.insert(key);
            isOpen = !isOpen;
        }
        if (isOpen)
        {
            ImGui::Indent(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x);
            ImGui::PushStyleColor(ImGuiCol_Text, kGrey);
            ImGui::TextWrapped("%s", it.text.c_str());
            ImGui::PopStyleColor();
            ImGui::Unindent(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x);
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
}

static void DrawNotes()
{
    static bool open = false;
    if (g_openNotes) { g_openNotes = false; ImGui::OpenPopup("What's new##notes"); open = true; }
    ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(ImGui::GetFontSize() * 44, vp->WorkSize.x * 0.9f), 0), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("What's new##notes", &open, ImGuiWindowFlags_NoSavedSettings))
    {
        if (!open) g_notesAction = nullptr;   // closed with the X
        return;
    }
    ImGui::TextWrapped("%s", g_notes.title.c_str());
    ImGui::TextColored(kGrey, "Click a line for the details.");
    if (g_notes.items.empty()) ImGui::TextColored(kGrey, "No changes listed for this part.");
    else DrawNotesList(g_notes, std::min(vp->WorkSize.y * 0.55f, ImGui::GetFontSize() * 26));
    std::string url;
    { std::lock_guard<std::mutex> l(g_app.lock); url = g_app.remote.notesUrl; }
    if (url.empty()) url = "https://github.com/artzox/BFI-Presenter/releases";
    if (ImGui::SmallButton("Full release notes on GitHub"))
        ShellExecuteW(nullptr, L"open", W(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    ImGui::Separator();
    if (g_notesAction)
    {
        if (ImGui::Button(g_notesVerb.c_str()))
        {
            g_lastNotes = g_notes; g_lastNotesPending = true; g_lastNotesOld = g_app.msg;
            g_runAfter = std::move(g_notesAction);
            g_notesAction = nullptr;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) { g_notesAction = nullptr; ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        bool show = LoadSetting(L"WhatsNewBeforeUpdate", L"1") == L"1";
        if (ImGui::Checkbox("Show this before updating", &show)) SaveSetting(L"WhatsNewBeforeUpdate", show ? L"1" : L"0");
        Tooltip("Off: Update starts right away; the What's new button next to the message afterwards still shows the changes.");
    }
    else if (ImGui::Button("Close")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

static void UpdateOutdated(bool vkOld)
{
    std::string layerErr;
    if (vkOld) layerErr = InstallVulkanLayer(g_app.src);
    std::vector<std::wstring> roots;
    for (auto &g : g_app.games)
    {
        St s = StatusOf(g);
        if ((s == St::Update || s == St::WrongBits) && g.route != Route::Vulkan) roots.push_back(g.root);
    }
    StartJob("Updating BFI Presenter in " + std::to_string(roots.size()) + " games...", roots,
             [](Game &g, Job &) { return InstallOrUpdate(g, g_app.src); },
             [vkOld, layerErr](Job &j) {
                 g_app.vk = DetectVulkanLayer();
                 std::string m = JobSummary(j, "Updated");
                 if (vkOld) m += layerErr.empty() ? " Vulkan layer updated." : " Vulkan layer: " + layerErr;
                 g_app.SetMsg(m, j.fail || !layerErr.empty());
             });
}

// ------------------------------------------------------------------ UI

static void DrawTop(HWND hwnd)
{
    // Release
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(kGrey, "Release");
    ImGui::SameLine(ImGui::CalcTextSize("Vulkan layer").x + ImGui::GetFontSize() * 1.5f);
    if (g_app.src.ok())
    {
        ImGui::Text("%s", g_app.src.label.c_str());
        ImGui::SameLine();
        ImGui::TextColored(kGrey, "(add-on %s, Vulkan layer %s%s%s)", g_app.src.dxVersion.empty() ? "-" : g_app.src.dxVersion.c_str(),
                           g_app.src.vkVersion.empty() ? "-" : g_app.src.vkVersion.c_str(),
                           g_app.src.shaderVersion.empty() ? "" : ", shader ", g_app.src.shaderVersion.c_str());
        if (!g_app.src.vkMissing.empty())
        {
            ImGui::SameLine();
            ImGui::TextColored(kOrange, "(no Vulkan layer: missing %s)", g_app.src.vkMissing.c_str());
            Tooltip("The DX add-on installs from this folder. To install or update the Vulkan layer, use the folder of the "
                    "extracted Vulkan zip (BFIPresenterVK), or a folder with both zips extracted into it.");
        }
    }
    else ImGui::TextColored(kOrange, "None yet: check GitHub or pick an extracted release folder");
    ImGui::SameLine();
    ImGui::BeginDisabled(g_app.busy);
    if (ImGui::Button("Check GitHub")) StartFetch();
    Tooltip("Downloads the latest BFI Presenter release from GitHub (artzox/BFI-Presenter) if it is newer than the one here.");
    ImGui::SameLine();
    if (ImGui::Button("Use folder..."))
    {
        std::wstring d = PickFolder(hwnd, L"Folder with an extracted BFI Presenter release (or test build)");
        if (!d.empty())
        {
            Source s = SourceFromFolder(d);
            if (s.ok()) { g_app.src = s; SaveSetting(L"Source", d); g_app.SetMsg("Using " + s.label, false); }
            else g_app.SetMsg("No BFI Presenter files (BFIPresenter.addon64 or BFIPresenterVK.dll) in that folder.", true);
        }
    }
    Tooltip("Use an extracted release or a test build from a folder instead of GitHub.");
    if (ManagerUpdateAvailable())
    {
        std::string v;
        { std::lock_guard<std::mutex> l(g_app.lock); v = g_app.remote.mgrVersion; }
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.55f, 0.30f, 1));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.26f, 0.65f, 0.36f, 1));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.16f, 0.45f, 0.24f, 1));
        if (ImGui::Button(("Update Manager to " + v).c_str()))
            ConfirmUpdate("BFI Presenter Manager " MANAGER_VERSION " \xE2\x86\x92 " + v, NotesFor("Manager", MANAGER_VERSION, v),
                          "Update Manager", [] { StartManagerUpdate(); });
        ImGui::PopStyleColor(3);
        Tooltip("Downloads the new Manager from GitHub, puts it in place of this one and restarts it. "
                "Your game list and settings are kept.");
    }
    ImGui::EndDisabled();
    {
        const char *kf = "Support on Ko-fi";
        const float w = ImGui::CalcTextSize(kf).x + ImGui::GetStyle().FramePadding.x * 2;
        const float x = ImGui::GetWindowContentRegionMax().x - w;
        ImGui::SameLine(x > ImGui::GetCursorPosX() ? x : 0.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.50f, 0.78f, 1));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.58f, 0.88f, 1));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.12f, 0.42f, 0.68f, 1));
        if (ImGui::Button(kf)) ShellExecuteW(nullptr, L"open", L"https://ko-fi.com/artzox", nullptr, nullptr, SW_SHOWNORMAL);
        ImGui::PopStyleColor(3);
        Tooltip("BFI Presenter is free. If it helps you, you can support its development on Ko-fi (ko-fi.com/artzox).");
    }

    // Vulkan layer
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(kGrey, "Vulkan layer");
    ImGui::SameLine(ImGui::CalcTextSize("Vulkan layer").x + ImGui::GetFontSize() * 1.5f);
    if (g_app.vk.installed)
    {
        bool old = !g_app.src.vkVersion.empty() && CompareVersions(g_app.vk.version, g_app.src.vkVersion) < 0;
        ImGui::TextColored(old ? kYellow : kGreen, "Installed v%s%s%s", g_app.vk.version.c_str(),
                           g_app.vk.machine ? " for all users" : " for your user", old ? " (update available)" : "");
        if (old)
        {
            ImGui::SameLine();
            if (ImGui::SmallButton("What's new##vk"))
                ShowNotes("Vulkan layer v" + g_app.vk.version + " \xE2\x86\x92 v" + g_app.src.vkVersion,
                          NotesFor("Vulkan", g_app.vk.version, g_app.src.vkVersion));
        }
    }
    else ImGui::TextColored(kGrey, "Not installed (only needed for Vulkan and DXVK games)");
    ImGui::SameLine();
    ImGui::TextColored(kGrey, g_app.vk.reshadeLayer ? "  ReShade Vulkan layer: yes%s%s" : "  ReShade Vulkan layer: no%s%s",
                       g_app.vk.reshadeVersion.empty() ? "" : " v", g_app.vk.reshadeVersion.c_str());
    ImGui::SameLine();
    ImGui::BeginDisabled(g_app.busy || g_app.src.vkDir.empty());
    if (ImGui::Button(g_app.vk.installed ? "Update layer" : "Install layer"))
    {
        auto act = [] {
            DoAction(IsElevated() || g_app.vk.machine ? "Vulkan layer installed for all users." : "Vulkan layer installed for your Windows user.",
                     InstallVulkanLayer(g_app.src));
        };
        if (g_app.vk.installed && !g_app.src.vkVersion.empty() && CompareVersions(g_app.vk.version, g_app.src.vkVersion) < 0)
            ConfirmUpdate("Vulkan layer v" + g_app.vk.version + " \xE2\x86\x92 v" + g_app.src.vkVersion,
                          NotesFor("Vulkan", g_app.vk.version, g_app.src.vkVersion), "Update layer", act);
        else act();
    }
    ImGui::EndDisabled();
    if (g_app.vk.installed)
    {
        ImGui::SameLine();
        if (ImGui::Button("Remove layer"))
        {
            std::string e = UninstallVulkanLayer();
            if (e.empty() && g_app.vk.machine && !IsElevated()) e = VkMachineElevated(false, g_app.vk.dir);
            DoAction("Vulkan layer removed.", e);
        }
        // SameLine only before a button that follows: a trailing SameLine put the Tools row on this line, its buttons
        // over the layer's status (installed for all users, ReShade's layer in order).
        if (!g_app.vk.machine)
        {
            ImGui::SameLine();
            if (ImGui::Button("All users"))
                DoAction("Vulkan layer registered for all users: it also loads in games run as administrator.",
                         VkMachineElevated(true, g_app.vk.dir));
            Tooltip("Registers the layer for all users (asks for administrator rights). Needed when games run as administrator "
                    "-- User Account Control turned off, Steam or the game set to run as administrator: Windows' Vulkan loader "
                    "then ignores per-user layers, and BFI Presenter doesn't load (no BFIPresenterVK.log).");
        }
        else if (g_app.vk.reshadeAfter)
        {
            ImGui::SameLine();
            if (ImGui::Button("Fix order"))
                DoAction("BFI Presenter is listed after ReShade again.", VkMachineElevated(true, g_app.vk.dir));
            Tooltip("Lists the BFI Presenter layer after ReShade's again (asks for administrator rights).");
        }
    }
    if (g_app.vk.installed && g_app.vk.reshadeAfter)
        WarnWrapped("ReShade's Vulkan layer is listed after BFI Presenter: its effects would run on every strobed refresh. %s",
                    g_app.vk.machine ? "Use Fix order." : "Use Update layer.");
    if (g_app.vk.installed && !g_app.vk.machine && !g_app.vk.elevatedWhy.empty())
        WarnWrapped("%s: per-user Vulkan layers don't load in games run as administrator. Use All users.",
                    CapFirst(g_app.vk.elevatedWhy).c_str());

    // Tools
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(kGrey, "Tools");
    ImGui::SameLine(ImGui::CalcTextSize("Vulkan layer").x + ImGui::GetFontSize() * 1.5f);
    ImGui::BeginDisabled(g_app.busy);
    if (ImGui::Button("Motion test")) StartTool(1);
    Tooltip("Moving test patterns (inspired by Blur Busters' TestUFO) as a program BFI Presenter hooks like a game: judge "
            "sharpness, cadence and strobe settings on the same picture on every display.\n\n"
            "Downloaded on first use and updated when a release brings a new one. It appears in the game list as "
            "BFI Motion Test, for installing ReShade and BFI Presenter there.");
    ImGui::SameLine();
    if (ImGui::Button("Test game")) StartTool(4);
    Tooltip("A small 3D game for trying frame warp, interpolation and the HUD settings on scenes known to be hard: a car seen from "
            "behind, a running character, a fence in fast turns. It can also load the GPU or CPU by a set time per frame, "
            "and its cap test runs through such loads to show what the automatic frame rate cap makes of them.\n\n"
            "Downloaded on first use. It appears in the game list as BFI Test Game, for installing ReShade and BFI Presenter there.\n"
            "The nvngx.dll next to it is a stand-in for NVIDIA DLSS written for this game: don't copy it into a real one.");
    ImGui::SameLine();
    if (ImGui::Button("Log analyzer")) StartTool(2);
    Tooltip("An offline page that charts a session from the presenter's timing logs (the CSV files) and ReShade.log: "
            "frame pacing, repeats and skips, the frame cap, frame generation. Downloaded on first use; opens in your browser.");
    ImGui::SameLine();
    if (ImGui::Button("Settings guide")) StartTool(3);
    Tooltip("Every setting in plain words, with recommended starting points per game type (PDF). Downloaded from the "
            "newest release on first use and when a release brings a new one; opens in your PDF viewer.");
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Video guide"))
        ShellExecuteW(nullptr, L"open", L"https://github.com/artzox/BFI-Presenter/blob/main/docs/videos.md", nullptr, nullptr, SW_SHOWNORMAL);
    Tooltip("BFI and BFI Presenter explained on video. Opens the list of videos in your browser.");
    {
        if (g_app.toolsVer == "?") g_app.toolsVer = CachedToolsVersion();
        const std::string &tv = g_app.toolsVer;
        if (!tv.empty() && tv != "0") { ImGui::SameLine(); ImGui::TextColored(kGrey, "(v%s)", tv.c_str()); }
    }

    BackupsRow();

    // GPU priority: whether games get the presenter's realtime GPU queue
    {
        static PrioState ps;
        static bool init = false;
        if (!init) { init = true; ps = RealtimeGpuPriorityState(); }
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(kGrey, "GPU priority");
        ImGui::SameLine(ImGui::CalcTextSize("Vulkan layer").x + ImGui::GetFontSize() * 1.5f);
        const std::wstring grantedAt = LoadSetting(L"PrioGrantedLogon", L"");
        const std::wstring logonNow = std::to_wstring(ps.logon);
        bool offerGrant = false;
        if (IsElevated())
            ImGui::TextColored(kGrey, "can't be checked while the Manager runs as administrator");
        else if (ps.held)
            ImGui::TextColored(kGreen, "Realtime: games get the presenter's realtime GPU queue");
        else if (!grantedAt.empty() && grantedAt == logonNow)
            ImGui::TextColored(kYellow, "Allowed for your account: sign out of Windows and back in to apply");
        else if (!grantedAt.empty())
        {
            ImGui::TextColored(kOrange, "Allowed, but Windows withholds it from programs not run as administrator");
            Tooltip("With an administrator account, Windows (User Account Control) gives programs a reduced set of rights unless "
                    "they run as administrator, and this right isn't in it. Games then keep the high-priority queue, which works "
                    "well in most games. Running the game (or its launcher) as administrator gives it realtime.");
        }
        else { ImGui::TextColored(kGrey, "High (realtime needs the 'Increase scheduling priority' right)"); offerGrant = true; }
        if (offerGrant)
        {
            ImGui::SameLine();
            ImGui::BeginDisabled(g_app.busy || ps.sid.empty());
            if (ImGui::SmallButton("Allow for my account..."))
            {
                const std::string e = GrantPriorityElevated(ps.sid);
                if (e.empty())
                {
                    SaveSetting(L"PrioGrantedLogon", logonNow);
                    g_app.SetMsg("'Increase scheduling priority' added to your account. Sign out of Windows and back in, then start a "
                                 "game: its ReShade.log says \"realtime GPU priority privilege enabled\".", false);
                }
                else g_app.SetMsg(e, true);
            }
            ImGui::EndDisabled();
            Tooltip("Adds the Windows right 'Increase scheduling priority' to your account (one administrator prompt), so games "
                    "can run the presenter's GPU queue at realtime priority, ahead of the game's own GPU work, without being run "
                    "as administrator. Takes effect after you sign out and back in. Windows gives rights to accounts, not to single "
                    "programs, so any program you run can then raise its own priority too; Remove takes it away again.");
        }
        else if (!IsElevated() && (ps.held || !grantedAt.empty()))
        {
            ImGui::SameLine();
            ImGui::BeginDisabled(g_app.busy || ps.sid.empty());
            if (ImGui::SmallButton("Remove..."))
            {
                const std::string e = GrantPriorityElevated(ps.sid, true);
                if (e.empty())
                {
                    SaveSetting(L"PrioGrantedLogon", L"");
                    g_app.SetMsg("'Increase scheduling priority' removed from your account. It stays in effect until you sign out of "
                                 "Windows; after that, games use the high-priority queue again.", false);
                }
                else g_app.SetMsg(e, true);
            }
            ImGui::EndDisabled();
            Tooltip("Takes the 'Increase scheduling priority' right away from your account again (one administrator prompt). "
                    "Applies after you sign out and back in.");
        }
    }

    ImGui::Separator();

    // Toolbar
    ImGui::BeginDisabled(g_app.busy);
    if (ImGui::Button("Rescan")) StartScan(true);
    Tooltip("Searches the selected libraries again (new or removed games). Games already known are checked again quickly. "
            "Connecting a drive (an external disk with a Steam library) starts a rescan by itself.");
    ImGui::SameLine();
    if (ImGui::Button("Libraries...")) g_app.showLibraries = true;
    Tooltip("Choose which stores to search and add folders with other games.");
    ImGui::SameLine();
    int nUpd = 0;
    for (auto &g : g_app.games) { St s = StatusOf(g); if ((s == St::Update || s == St::WrongBits) && g.route != Route::Vulkan) nUpd++; }
    bool vkOld = g_app.vk.installed && !g_app.src.vkVersion.empty() && CompareVersions(g_app.vk.version, g_app.src.vkVersion) < 0;
    ImGui::BeginDisabled(!g_app.src.ok() || (nUpd == 0 && !vkOld));
    char lbl[64];
    snprintf(lbl, 64, "Update outdated (%d%s)", nUpd, vkOld ? " + layer" : "");
    bool clicked = ImGui::Button(lbl);
    if (clicked)
    {
        // What's new for everything it updates: the DX add-on and shader from the oldest version installed, and the layer.
        std::string dxFrom, shFrom;
        bool dxAny = false, shAny = false;
        for (auto &g : g_app.games)
        {
            if (StatusOf(g) != St::Update || g.route == Route::Vulkan) continue;
            if (g.route == Route::Shader) { if (!shAny || CompareVersions(g.shaderVersion, shFrom) < 0) shFrom = g.shaderVersion; shAny = true; }
            else { if (!dxAny || CompareVersions(g.addonVersion, dxFrom) < 0) dxFrom = g.addonVersion; dxAny = true; }
        }
        std::vector<ChangeItem> items;
        auto add = [&items](std::vector<ChangeItem> v) { items.insert(items.end(), v.begin(), v.end()); };
        if (dxAny) add(NotesFor("DX", dxFrom, g_app.src.dxVersion, "DX add-on"));
        if (vkOld) add(NotesFor("Vulkan", g_app.vk.version, g_app.src.vkVersion, "Vulkan layer"));
        if (shAny) add(NotesFor("Shader", shFrom, g_app.src.shaderVersion, "Shader"));
        std::string title = "Update " + std::to_string(nUpd) + (nUpd == 1 ? " game" : " games") + (vkOld ? " and the Vulkan layer" : "") +
                            " to " + (g_app.src.dxVersion.empty() ? g_app.src.vkVersion : g_app.src.dxVersion);
        clicked = false;
        ConfirmUpdate(title, items, "Update", [vkOld] { UpdateOutdated(vkOld); });
    }
    Tooltip("Updates every game whose BFI Presenter add-on is older than the selected release (or built for the wrong "
            "bitness), and the Vulkan layer if it is older. No ticks needed; for a chosen set of games, tick them and "
            "use the buttons on the right.");
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
    ImGui::InputTextWithHint("##search", "Search games", g_app.search, sizeof(g_app.search));
    if (g_app.search[0])
    {
        ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
        if (ImGui::Button("x##clearsearch")) g_app.search[0] = 0;
        Tooltip("Clear the search");
    }
    ImGui::SameLine();
    ImGui::Checkbox("Only games with ReShade, BFI or a tested entry", &g_app.onlyRelevant);
    ImGui::SameLine();
    ImGui::Checkbox("Only tested games", &g_app.onlyTested);
    Tooltip("Only games in the tested-games list: tested here (\"yes\", or \"partly\": working with something off, "
            "e.g. without frame generation) or reported working by a user (\"user\"). Hover a game's Tested cell for its notes.");
    ImGui::SameLine();
    if (ImGui::Button("Columns")) ImGui::OpenPopup("##columns");
    Tooltip("Choose which columns are shown. Drag a column header to move it (e.g. less important ones to the right), "
            "drag a header's edge to resize it; right-clicking a header opens this menu too. The layout is remembered.");
    if (ImGui::BeginPopup("##columns"))
    {
        static const char *names[] = { "", "Game", "Tested", "Store", "Bits", "API", "HDR", "ReShade", "BFI Presenter",
                                       "G-SYNC", "VSync", "Power", "Status" };
        for (int c = 2; c < 12; c++)
        {
            bool on = g_app.colShown[c];
            if (ImGui::MenuItem(names[c], nullptr, on)) g_app.colToggle = c;
        }
        ImGui::Separator();
        ImGui::TextColored(kGrey, "Game and Status are always shown.");
        if (ImGui::MenuItem("Reset columns")) g_app.colReset = true;
        Tooltip("Back to the default order and widths, every column shown.");
        ImGui::EndPopup();
    }

    if (g_app.busy)
    {
        std::lock_guard<std::mutex> l(g_app.lock);
        ImGui::TextColored(kAccent, "%s", g_app.busyText.c_str());
    }
    else if (!g_app.msg.empty())
    {
        if (g_app.needAdmin)
        {
            if (ImGui::SmallButton("Restart as administrator")) RestartAsAdmin();
            ImGui::SameLine();
        }
        if (g_lastNotesPending && g_app.msg != g_lastNotesOld) { g_lastNotesFor = g_app.msgErr ? "" : g_app.msg; g_lastNotesPending = false; }
        if (!g_lastNotes.items.empty() && g_app.msg == g_lastNotesFor)
        {
            if (ImGui::SmallButton("What's new##last")) ShowNotes(g_lastNotes.title, g_lastNotes.items);
            ImGui::SameLine();
        }
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(g_app.msgErr ? kRed : kGreen, "%s", g_app.msg.c_str());
        ImGui::PopTextWrapPos();
    }
    else ImGui::TextUnformatted("");
}

// The HDR column: PCGamingWiki's row, with "mod" also when RenoDX or Luma lists the game.
static int ShownHdr(const Game &g)
{
    const int h = g.pcgwKnown ? g.pcgwHdr : HdrUnknown;
    if (h == HdrNative || h == HdrLimited) return h;
    if (!g.hdrMods.empty()) return HdrMod;
    return h;
}

static void DrawTable(float height)
{
    // Columns keep their own width (drag the header borders; remembered in manager_ui.ini) and the table scrolls
    // sideways when the pane is narrower than all of them, instead of squeezing the headers to "St..." / "G-...".
    ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX |
                         ImGuiTableFlags_Resizable | ImGuiTableFlags_Reorderable | ImGuiTableFlags_Hideable |
                         ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_Sortable;
    const float em = ImGui::GetFontSize();
    // "games3": the Tested column was added after Game (1.3.20); "games2": HDR after API (1.3.16). A new id, or the old
    // saved layout would put widths, order and hidden flags on the wrong columns.
    if (!ImGui::BeginTable("games3", 13, tf, ImVec2(0, height))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("##pick", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize | ImGuiTableColumnFlags_NoSort, ImGui::GetFrameHeight());
    ImGui::TableSetupColumn("Game", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_NoHide, em * 15.0f);
    ImGui::TableSetupColumn("Tested", ImGuiTableColumnFlags_WidthFixed, em * 4.0f);
    ImGui::TableSetupColumn("Store", ImGuiTableColumnFlags_WidthFixed, em * 4.0f);
    ImGui::TableSetupColumn("Bits", ImGuiTableColumnFlags_WidthFixed, em * 3.2f);
    ImGui::TableSetupColumn("API", ImGuiTableColumnFlags_WidthFixed, em * 8.0f);
    ImGui::TableSetupColumn("HDR", ImGuiTableColumnFlags_WidthFixed, em * 4.5f);
    ImGui::TableSetupColumn("ReShade", ImGuiTableColumnFlags_WidthFixed, em * 5.5f);
    ImGui::TableSetupColumn("BFI Presenter", ImGuiTableColumnFlags_WidthFixed, em * 8.5f);
    ImGui::TableSetupColumn("G-SYNC", ImGuiTableColumnFlags_WidthFixed, em * 4.5f);
    ImGui::TableSetupColumn("VSync", ImGuiTableColumnFlags_WidthFixed, em * 6.0f);
    ImGui::TableSetupColumn("Power", ImGuiTableColumnFlags_WidthFixed, em * 8.0f);
    ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoHide, em * 8.0f);
    // The Columns menu (outside the table) asks; columns can only be shown or hidden from inside it.
    if (g_app.colReset) { ImGui::TableResetSettings(ImGui::GetCurrentTable()); g_app.colReset = false; }
    if (g_app.colToggle >= 0)
    {
        const int c = g_app.colToggle;
        ImGui::TableSetColumnEnabled(c, !(ImGui::TableGetColumnFlags(c) & ImGuiTableColumnFlags_IsEnabled));
        g_app.colToggle = -1;
    }
    for (int c = 0; c < 13; c++) g_app.colShown[c] = (ImGui::TableGetColumnFlags(c) & ImGuiTableColumnFlags_IsEnabled) != 0;
    std::vector<int> vis;
    for (int i = 0; i < (int)g_app.games.size(); i++)
        if (Matches(g_app.games[i], g_app.search) && (!g_app.onlyRelevant || Relevant(g_app.games[i])) &&
            (!g_app.onlyTested || !g_app.games[i].tested.empty()))
            vis.push_back(i);
    // Sorting: click a header (again to reverse). The order is applied to the rows shown, the list itself stays.
    static int sortCol = 1;
    static bool sortAsc = true;
    if (ImGuiTableSortSpecs *ss = ImGui::TableGetSortSpecs())
        if (ss->SpecsCount > 0)
        {
            sortCol = ss->Specs[0].ColumnIndex;
            sortAsc = ss->Specs[0].SortDirection != ImGuiSortDirection_Descending;
        }
    {
        auto low = [](std::string s) { for (auto &c : s) c = (char)tolower((unsigned char)c); return s; };
        auto key = [&](const Game &g) -> std::string {
            char b[32];
            switch (sortCol)
            {
            case 2: { int r = 9; TestedShort(g, &r); snprintf(b, 32, "%d", r); return b; }
            case 3: return low(g.store);
            case 4: snprintf(b, 32, "%02d", g.bits); return b;
            case 5: return ApiText(g.apis);
            case 6: { static const char *ord[] = { "9", "0", "3", "1", "2", "4" }; const int h = ShownHdr(g); return h >= 0 && h <= 5 ? ord[h] : "9"; }
            case 7: return g.reshade ? g.reshadeDll.version : std::string();
            case 8: return g.route == Route::Vulkan ? (g.ini ? "vulkan" : "") : g.route == Route::Shader ? g.shaderVersion : g.addonVersion;
            case 9: return g.nvKnown ? std::string(g.nvVrrOwn ? "0" : "1") + VrrText(g.nvVrr) : "2";
            case 10: return g.nvKnown ? std::string(g.nvVsyncOwn ? "0" : "1") + VsyncText(g.nvVsync) : "2";
            case 11: return g.nvKnown ? std::string(g.nvPowerOwn ? "0" : "1") + PowerText(g.nvPower) : "2";
            case 12: snprintf(b, 32, "%02d", (int)StatusOf(g)); return b;
            default: return low(g.name);
            }
        };
        auto ver = sortCol == 7 || sortCol == 8;
        std::stable_sort(vis.begin(), vis.end(), [&](int a, int b) {
            const Game &x = g_app.games[a], &y = g_app.games[b];
            std::string kx = key(x), ky = key(y);
            int c = ver ? CompareVersions(kx, ky) : kx.compare(ky);
            if (c == 0) return low(x.name) < low(y.name);
            return sortAsc ? c < 0 : c > 0;
        });
    }
    auto picked = [](int i) { return g_app.picked.count(g_app.games[i].root) != 0; };
    auto setPicked = [](int i, bool on) { if (on) g_app.picked.insert(g_app.games[i].root); else g_app.picked.erase(g_app.games[i].root); };
    auto pickRange = [&](int fromIdx, int toIdx, bool add) {
        int a = -1, b = -1;
        for (int k = 0; k < (int)vis.size(); k++) { if (vis[k] == fromIdx) a = k; if (vis[k] == toIdx) b = k; }
        if (b < 0) return;
        if (a < 0) a = b;
        if (!add) g_app.picked.clear();
        for (int k = std::min(a, b); k <= std::max(a, b); k++) setPicked(vis[k], true);
    };

    // header: a checkbox that ticks or clears every game shown
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
    ImGui::TableSetColumnIndex(0);
    {
        int n = 0;
        for (int i : vis) if (picked(i)) n++;
        bool all = !vis.empty() && n == (int)vis.size();
        bool mixed = n > 0 && !all;
        if (mixed) ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
        if (ImGui::Checkbox("##all", &all)) for (int i : vis) setPicked(i, all);
        if (mixed) ImGui::PopItemFlag();     // pop what was pushed, whatever the click changed
        Tooltip("Tick or clear all games shown (Ctrl+A ticks all, Esc clears)");
    }
    for (int c = 1; c < 13; c++)
    {
        if (!ImGui::TableSetColumnIndex(c)) continue;
        ImGui::TableHeader(ImGui::TableGetColumnName(c));
        if (c == 2)
            Tooltip("The tested-games list (docs/tested-games.md):\n"
                    "yes: tested here and working.\n"
                    "partly: working with something off (e.g. without frame generation, or without a mod).\n"
                    "user: reported working by a user (who and where in the notes).\n"
                    "Hover a game's cell for its notes; \"Only tested games\" above shows just these.");
        if (c == 6)
            Tooltip("Whether the game has its own HDR output, from PCGamingWiki.\n"
                    "native: the game outputs HDR itself; BFI Presenter strobes it as it is.\n"
                    "no: SDR only. With Windows HDR on, BFI Presenter's SDR to HDR (SdrToHdr) gives the lit refresh "
                    "headroom so BFI doesn't dim the picture (Vulkan, DX11, DX9 and OpenGL games).\n"
                    "limited: HDR with caveats (see the game's PCGamingWiki page).\n"
                    "mod: SDR, but an HDR mod exists: listed by RenoDX or Luma (hover for which), or PCGamingWiki says a fix adds it. "
                    "With one installed, SDR to HDR stays off by itself.\n"
                    "?: not on PCGamingWiki, or its page doesn't say.");
    }

    // Keyboard: Up/Down/PageUp/PageDown/Home/End move the selection itself (Shift extends the ticks),
    // Ctrl+A ticks every game shown, Esc clears the ticks.
    bool scrollToSel = false;
    if (!vis.empty() && !ImGui::GetIO().WantTextInput && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
    {
        int pos = -1;
        for (int k = 0; k < (int)vis.size(); k++) if (vis[k] == g_app.sel) pos = k;
        int page = std::max(1, (int)(height / ImGui::GetFrameHeightWithSpacing()) - 2), np = pos;
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) np = pos < 0 ? 0 : pos + 1;
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) np = pos < 0 ? 0 : pos - 1;
        if (ImGui::IsKeyPressed(ImGuiKey_PageDown)) np = pos < 0 ? 0 : pos + page;
        if (ImGui::IsKeyPressed(ImGuiKey_PageUp)) np = pos < 0 ? 0 : pos - page;
        if (ImGui::IsKeyPressed(ImGuiKey_Home)) np = 0;
        if (ImGui::IsKeyPressed(ImGuiKey_End)) np = (int)vis.size() - 1;
        if (np != pos)
        {
            np = std::max(0, std::min(np, (int)vis.size() - 1));
            int anchor = g_app.sel;
            g_app.sel = vis[np];
            scrollToSel = true;
            if (ImGui::GetIO().KeyShift) pickRange(anchor < 0 ? vis[np] : anchor, vis[np], true);
        }
        if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A)) for (int i : vis) setPicked(i, true);
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) g_app.picked.clear();
    }

    for (int i : vis)
    {
        Game &g = g_app.games[i];
        ImGui::TableNextRow();
        ImGui::PushID(i);
        ImGui::TableNextColumn();
        bool pk = picked(i);
        if (ImGui::Checkbox("##p", &pk)) setPicked(i, pk);
        ImGui::TableNextColumn();
        if (ImGui::Selectable(g.name.c_str(), g_app.sel == i || pk, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap))
        {
            ImGuiIO &io = ImGui::GetIO();
            if (io.KeyShift && g_app.sel >= 0) pickRange(g_app.sel, i, io.KeyCtrl);
            else if (io.KeyCtrl) setPicked(i, !pk);
            else if (!g_app.picked.empty()) g_app.picked.clear();     // a plain click shows one game
            g_app.sel = i;
        }
        if (scrollToSel && g_app.sel == i) ImGui::SetScrollHereY(0.5f);
        ImGui::PopID();
        ImGui::TableNextColumn();
        {
            ImVec4 c;
            const char *w = TestedShort(g, nullptr, &c);
            if (*w) ImGui::TextColored(c, "%s", w); else ImGui::TextColored(kGrey, "-");
            if (*w && ImGui::IsItemHovered())
            {
                ImGui::BeginTooltip();
                ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
                ImGui::TextUnformatted(g.tested.c_str());
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            }
        }
        ImGui::TableNextColumn(); ImGui::TextColored(kGrey, "%s", g.store.c_str());
        ImGui::TableNextColumn(); if (g.bits) ImGui::Text("%d", g.bits); else ImGui::TextColored(kGrey, "?");
        ImGui::TableNextColumn(); ImGui::TextUnformatted(g.exe.empty() ? "" : ApiText(g.apis).c_str());
        ImGui::TableNextColumn();
        {
            const int h = ShownHdr(g);
            if (h == HdrUnknown) ImGui::TextColored(kGrey, "?");
            else ImGui::TextColored(h == HdrNative ? kGreen : h == HdrNa ? kGrey : kText, "%s", HdrText(h));
            if (h == HdrMod && !g.hdrMods.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", g.hdrMods.c_str());
        }
        ImGui::TableNextColumn();
        if (g.reshade) ImGui::Text("%s", g.reshadeDll.version.empty() ? "yes" : g.reshadeDll.version.c_str());
        else if (g.route == Route::Vulkan && g.reshadeVkIni && g_app.vk.reshadeLayer) ImGui::Text("Vulkan %s", g_app.vk.reshadeVersion.c_str());
        else ImGui::TextColored(kGrey, "-");
        ImGui::TableNextColumn();
        if (g.route == Route::Vulkan) { if (g.ini) ImGui::Text("Vulkan (ini)"); else ImGui::TextColored(kGrey, "-"); }
        else if (g.route == Route::Shader && !g.shaderPath.empty()) ImGui::Text("shader %s%s", g.shaderVersion.c_str(), g.shaderOn ? "" : " (off)");
        else if (!g.addonPath.empty()) ImGui::Text("%s%s", g.addonVersion.c_str(), g.addonWrongBits ? " (wrong bits)" : "");
        else ImGui::TextColored(kGrey, "-");
        ImGui::TableNextColumn();
        if (!g.nvKnown) ImGui::TextColored(kGrey, "-");
        else ImGui::TextColored(g.nvVrrOwn ? (g.nvVrr == kVrrForceOff || g.nvVrr == kVrrFixedRefresh ? kGreen : kText) : kGrey, "%s", VrrText(g.nvVrr).c_str());
        ImGui::TableNextColumn();
        if (!g.nvKnown) ImGui::TextColored(kGrey, "-");
        else ImGui::TextColored(g.nvVsyncOwn ? (g.nvVsync == kVsyncForceOff || g.nvVsync == kVsyncFast ? kRed : kText) : kGrey, "%s", VsyncText(g.nvVsync).c_str());
        ImGui::TableNextColumn();
        if (!g.nvKnown) ImGui::TextColored(kGrey, "-");
        else ImGui::TextColored(g.nvPowerOwn ? (g.nvPower == kPowerMax ? kGreen : kText) : kGrey, "%s",
                                g.nvPower == kPowerMax ? "max performance" : PowerText(g.nvPower).c_str());
        ImGui::TableNextColumn(); StatusText(g);
    }
    ImGui::EndTable();
}

static void RequestInstall(const std::vector<Game *> &list);

// What's new for one game's update: the part it uses and its installed version.
struct GameNotes { const char *tag; std::string from, to, title; };
static GameNotes NotesOf(const Game &g)
{
    GameNotes n;
    if (g.route == Route::Vulkan) { n.tag = "Vulkan"; n.from = g_app.vk.version; n.to = g_app.src.vkVersion; n.title = "Vulkan layer"; }
    else if (g.route == Route::Shader) { n.tag = "Shader"; n.from = g.shaderVersion; n.to = g_app.src.shaderVersion; n.title = "BFI shader"; }
    else { n.tag = "DX"; n.from = g.addonVersion; n.to = g_app.src.dxVersion; n.title = "DX add-on"; }
    n.title = g.name + ": " + n.title + " v" + n.from + " \xE2\x86\x92 v" + n.to;
    return n;
}

static void DrawActions(Game &g)
{
    St s = StatusOf(g);
    bool canInstall = g_app.src.ok() && !g.exe.empty() &&
                      ((g.route == Route::Vulkan && !g_app.src.vkDir.empty()) ||
                       (g.route == Route::Shader && g.reshade && !g_app.src.shaderFile.empty()) ||
                       ((g.route == Route::Addon64 || g.route == Route::Addon32) && g.reshade && !g_app.src.dxDir.empty()));
    const char *verb = (s == St::Update || s == St::WrongBits) ? "Update" : (s == St::Installed ? "Reinstall" : "Install");
    ImGui::BeginDisabled(!canInstall || (s == St::Installed && g.route == Route::Vulkan));
    if (ImGui::Button(verb))
    {
        if (s == St::Update)
        {
            const std::wstring root = g.root;
            auto act = [root] {
                for (auto &x : g_app.games) if (x.root == root) { RequestInstall({ &x }); break; }
            };
            const GameNotes gn = NotesOf(g);
            ConfirmUpdate(gn.title, NotesFor(gn.tag, gn.from, gn.to), "Update", act);
        }
        else RequestInstall({ &g });
    }
    ImGui::EndDisabled();
    if (s == St::Update)
    {
        ImGui::SameLine();
        if (ImGui::Button("What's new"))
        {
            const GameNotes gn = NotesOf(g);
            ShowNotes(gn.title, NotesFor(gn.tag, gn.from, gn.to));
        }
    }
    if (!g_app.src.ok()) { ImGui::SameLine(); ImGui::TextColored(kGrey, "(pick a release first)"); }
    SameLineIfFits(ButtonW("Remove"));
    bool installed = !g.addonPath.empty() || g.ini || !g.shaderPath.empty();
    ImGui::BeginDisabled(!installed);
    if (ImGui::Button("Remove")) DoAction("Removed from " + g.name, Remove(g, g_app.removeIni));
    SameLineIfFits(ImGui::GetFrameHeight() + ButtonW("Remove deletes the ini too"));
    ImGui::Checkbox("Remove deletes the ini too", &g_app.removeIni);
    Tooltip("For Remove only. The ini holds this game's settings; the add-on writes it on the game's first start, so installing never needs it. "
            "For Vulkan games the ini is what turns the layer on, so Remove always deletes it there.");
    ImGui::EndDisabled();
    SameLineIfFits(ButtonW("Undo last change"));
    ImGui::BeginDisabled(!CanRevert(g));
    if (ImGui::Button("Undo last change")) DoAction("Reverted the last change in " + g.name, Revert(g));
    Tooltip("Puts back the files the last install, update or remove in this game replaced. Click again to go one more step back.");
    ImGui::EndDisabled();
    SameLineIfFits(ButtonW("Open ini"));
    ImGui::BeginDisabled(!g.ini);
    if (ImGui::Button("Open ini")) OpenInExplorer(g.iniPath, false);
    ImGui::EndDisabled();
}

static bool CanInstall(const Game &g)
{
    return g_app.src.ok() && !g.exe.empty() &&
           ((g.route == Route::Vulkan && !g_app.src.vkDir.empty()) ||
            (g.route == Route::Shader && g.reshade && !g_app.src.shaderFile.empty()) ||
            ((g.route == Route::Addon64 || g.route == Route::Addon32) && g.reshade && !g_app.src.dxDir.empty()));
}

// What "Install / update" would do for a ticked game ("" = it will be installed or updated).
static std::string BatchSkip(const Game &g)
{
    St s = StatusOf(g);
    if (s == St::Installed) return "up to date";
    if (s == St::NoExe) return "no executable";
    if (s == St::Unsupported) return "not supported";
    if (s == St::NeedsReShade) return "needs ReShade";
    if (!CanInstall(g)) return g_app.src.ok() ? "not in this release" : "pick a release first";
    return {};
}

static bool IsGlAddon(const Game &g) { return (g.apis & ApiGL) && (g.route == Route::Addon64 || g.route == Route::Addon32); }

static std::string EffectNames(int mask)
{
    std::string n;
    for (int i = 0; i < kEffects; i++) if (mask & (1 << i)) n += (n.empty() ? "" : " and ") + std::string(kEffect[i].name);
    return n;
}

// Install or update, then (if chosen) set G-SYNC off / Vertical Sync Force on in each game's NVIDIA profile,
// and for OpenGL games the Vulkan/OpenGL present method to Prefer layered on DXGI swapchain.
static void RunInstall(const std::vector<Game *> &list, bool nvGsync, bool nvVsync, bool nvGl, bool rsVk = false, bool nvPower = false,
                       int fxMask = 0, const std::string &fxErr = "")
{
    std::vector<std::wstring> roots;
    for (auto *g : list) roots.push_back(g->root);
    std::string one = list.size() == 1 ? list[0]->name : "";
    StartJob("Installing BFI Presenter in " + std::to_string(roots.size()) + " games...", roots,
             [nvGsync, nvVsync, nvGl, rsVk, nvPower, fxMask](Game &g, Job &j) {
                 std::string e = InstallOrUpdate(g, g_app.src);
                 if (!e.empty()) return e;
                 // Vulkan games: ReShade's Vulkan layer for the settings window, unless the tested list says the game
                 // doesn't start with ReShade (DOOM Eternal)
                 if (rsVk && g.route == Route::Vulkan && g_app.vk.reshadeLayer && !g.reshadeVkIni &&
                     g.tested.find("without ReShade") == std::string::npos)
                     SetReShadeVulkan(g, true, nullptr);
                 if (fxMask)
                 {
                     const std::string fe = InstallEffects(g, fxMask);
                     if (fe.empty()) j.fxOk++;
                     else { j.fxFail++; if (j.note.empty()) j.note = g.name + ": " + fe; }
                 }
                 const bool gl = nvGl && IsGlAddon(g);
                 if (g_app.nvOk && (nvGsync || nvVsync || gl || nvPower))
                 {
                     std::string ne = NvSet(g, nvGsync ? kVrrForceOff : -2, nvVsync ? kVsyncForceOn : -2, gl ? kGlPresentLayered : -2,
                                            nvPower ? kPowerMax : -2);
                     if (!ne.empty()) { j.nvFail++; if (j.nvErr.empty()) j.nvErr = ne; }
                 }
                 return std::string();
             },
             [one, nvGsync, nvVsync, nvGl, nvPower, fxMask, fxErr](Job &j) {
                 g_app.vk = DetectVulkanLayer();
                 std::string m = (!one.empty() && j.ok == 1) ? "Installed in " + one + "." : JobSummary(j, "Installed or updated");
                 if (!one.empty() && j.fail) m = "Failed: " + j.firstErr;
                 if (j.nvFail) m += " NVIDIA settings not changed: " + j.nvErr;
                 else if (j.ok && (nvGsync || nvVsync || nvPower) && g_app.nvOk)
                     m += std::string(" NVIDIA:") + (nvGsync ? " G-SYNC off" : "") + (nvVsync ? " VSync force on" : "") +
                          (nvPower ? " power: prefer maximum performance" : "") + (nvGl ? " (OpenGL: present layered on DXGI)" : "") + ".";
                 if (j.fxOk)
                     m += " " + EffectNames(fxMask) + " added" + (j.fxFail ? " in " + std::to_string(j.fxOk) + (j.fxOk == 1 ? " game" : " games") : std::string()) +
                          ": turn " + (fxMask == 3 ? "them" : "it") + " on in ReShade's list in the game (Home key).";
                 if (j.fxFail) m += " Shaders not added in " + std::to_string(j.fxFail) + (j.fxFail == 1 ? " game. " : " games. ") + j.note;
                 if (!fxErr.empty()) m += " Shaders not added. " + fxErr;
                 g_app.SetMsg(m, j.fail || j.nvFail || j.fxFail || !fxErr.empty());
                 if (j.nvFail && NvNeedsAdmin(j.nvErr)) g_app.needAdmin = true;
             });
}

static std::string RiskWhy(const Game &g)
{
    if (!g.antiCheat.empty()) return g.antiCheat == "anti-cheat" ? "anti-cheat in its folder" : g.antiCheat;
    return g.online ? "multiplayer on Steam" : "";
}

// Games played online or with anti-cheat that the action would put ReShade (or the add-on) into for the first time.
static std::vector<const Game *> RiskyNew(const std::vector<std::wstring> &roots, int kind)
{
    std::vector<const Game *> out;
    for (auto &r : roots)
        for (auto &g : g_app.games)
            if (g.root == r && OnlineRisk(g) && (kind == 1 ? !g.reshade : (g.addonPath.empty() && g.shaderPath.empty())))
                out.push_back(&g);
    return out;
}

static void RequestInstallNow(const std::vector<Game *> &list);
static void RequestInstall(const std::vector<Game *> &list)
{
    if (list.empty()) return;
    std::vector<std::wstring> roots;
    for (auto *g : list) roots.push_back(g->root);
    if (!RiskyNew(roots, 0).empty()) { g_app.riskAll = roots; g_app.riskKind = 0; g_app.openRisk = true; return; }
    RequestInstallNow(list);
}

static void RequestReShade(const std::string &ver, const std::vector<std::wstring> &roots)
{
    if (!RiskyNew(roots, 1).empty()) { g_app.riskAll = roots; g_app.riskKind = 1; g_app.riskVer = ver; g_app.openRisk = true; return; }
    StartReShade(ver, roots);
}

static void DrawRiskQuestion()
{
    static bool open = false;
    if (g_app.openRisk) { g_app.openRisk = false; ImGui::OpenPopup("Online games"); open = true; }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 36, 0), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Online games", &open, ImGuiWindowFlags_NoSavedSettings)) return;
    const std::vector<const Game *> risky = RiskyNew(g_app.riskAll, g_app.riskKind);
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(kOrange, "%s", risky.size() == 1 ? "This game is played online or uses anti-cheat:" :
                                                         "These games are played online or use anti-cheat:");
    ImGui::PopTextWrapPos();
    int shown = 0;
    for (auto *g : risky)
    {
        if (++shown > 12) { ImGui::TextColored(kGrey, "  ... and %d more", (int)risky.size() - 12); break; }
        ImGui::Text("  %s", g->name.c_str());
        ImGui::SameLine();
        ImGui::TextColored(kGrey, "(%s)", RiskWhy(*g).c_str());
    }
    ImGui::Spacing();
    ImGui::TextWrapped("BFI Presenter installs ReShade with add-on support (a DLL next to the game's exe) and its own add-on. "
                       "Anti-cheat systems can treat that as cheating, and playing online with it can get your account banned. "
                       "Install at your own discretion: it is safest in single-player or offline games.");
    ImGui::Separator();
    auto go = [](std::vector<std::wstring> roots) {
        if (roots.empty()) return;
        if (g_app.riskKind == 1) { StartReShade(g_app.riskVer, roots); return; }
        std::vector<Game *> list;
        for (auto &r : roots) for (auto &g : g_app.games) if (g.root == r) list.push_back(&g);
        RequestInstallNow(list);
    };
    if (ImGui::Button("Install anyway")) { ImGui::CloseCurrentPopup(); go(g_app.riskAll); }
    const bool others = risky.size() < g_app.riskAll.size();
    if (others)
    {
        ImGui::SameLine();
        if (ImGui::Button("Leave these out"))
        {
            std::vector<std::wstring> rest;
            for (auto &r : g_app.riskAll)
            {
                bool bad = false;
                for (auto *g : risky) if (g->root == r) bad = true;
                if (!bad) rest.push_back(r);
            }
            ImGui::CloseCurrentPopup();
            go(rest);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

static void RequestInstallNow(const std::vector<Game *> &list)
{
    if (list.empty()) return;
    bool ask = LoadSetting(L"NvAskOnInstall", L"1") == L"1";
    if (ask)
    {
        g_app.instPending.clear();
        for (auto *g : list) g_app.instPending.push_back(g->root);
        g_app.openInstall = true;
        return;
    }
    RunInstall(list, g_app.nvOk && LoadSetting(L"NvGsyncOff", L"1") == L"1" && LoadSetting(L"NvAskOnInstall", L"1") == L"0",
               g_app.nvOk && LoadSetting(L"NvVsyncOn", L"1") == L"1" && LoadSetting(L"NvAskOnInstall", L"1") == L"0",
               g_app.nvOk && LoadSetting(L"NvGlLayered", L"1") == L"1" && LoadSetting(L"NvAskOnInstall", L"1") == L"0", false,
               g_app.nvOk && LoadSetting(L"NvPowerMax", L"1") == L"1" && LoadSetting(L"NvAskOnInstall", L"1") == L"0");
}

static void DrawInstallQuestion()
{
    static bool open = false, asked = false;
    if (g_app.openInstall) { asked = true; g_app.openInstall = false; ImGui::OpenPopup("Install BFI Presenter"); open = true; }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 34, 0), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Install BFI Presenter", &open, ImGuiWindowFlags_NoSavedSettings)) return;
    std::vector<Game *> list;
    for (auto &root : g_app.instPending)
        for (auto &g : g_app.games) if (g.root == root) list.push_back(&g);
    if (list.size() == 1) ImGui::TextWrapped("Install BFI Presenter in %s.", list[0]->name.c_str());
    else ImGui::TextWrapped("Install or update BFI Presenter in %d games.", (int)list.size());
    ImGui::Spacing();
    static bool gs = true, vs = true, gl = true, pw = true, askAgain = true, init = false;
    if (!init)
    {
        init = true;
        gs = LoadSetting(L"NvGsyncOff", L"1") == L"1";
        vs = LoadSetting(L"NvVsyncOn", L"1") == L"1";
        gl = LoadSetting(L"NvGlLayered", L"1") == L"1";
        pw = LoadSetting(L"NvPowerMax", L"1") == L"1";
    }
    bool anyGl = false, anyVk = false;
    for (auto *g : list) { if (IsGlAddon(*g)) anyGl = true; if (g->route == Route::Vulkan && !g->reshadeVkIni) anyVk = true; }
    static bool rsVk = true;
    // the shaders: never ticked from the last time; only an older copy in the one game is offered as an update
    static bool fx[kEffects] = {};
    if (asked)
    {
        asked = false;
        for (int i = 0; i < kEffects; i++) fx[i] = list.size() == 1 && EffectOutdated(*list[0], i);
    }
    if (g_app.nvOk)
    {
    ImGui::TextUnformatted("Also change these NVIDIA settings in the game's profile:");
    ImGui::Checkbox("G-SYNC off for the game (fixed 120 Hz)", &gs);
    Tooltip("With G-SYNC on, VRR can take over from the presenter's steady presents and the strobe flickers or drops "
            "below 120 Hz (Control, Undying). Same as NVIDIA Profile Inspector: G-SYNC = Force off.");
    ImGui::Checkbox("Vertical Sync: Force on", &vs);
    Tooltip("Games that ignore VSync otherwise tear or run unpaced (Resonance). Never use Force off or Fast Sync with BFI.");
    ImGui::Checkbox("Power management: Prefer maximum performance", &pw);
    Tooltip("Keeps the graphics card at full clocks while the game runs instead of letting it clock down between frames, so "
            "the presenter's refreshes aren't held up by the card ramping back up. Only for this game; uses a little more power.");
    if (anyGl)
    {
        ImGui::Checkbox("OpenGL: present method Prefer layered on DXGI swapchain", &gl);
        Tooltip("Older OpenGL games (Need for Speed: Porsche Unleashed, DOOM 3 BFG) block the presenter -- it runs at 20-30 fps -- "
                "until their NVIDIA profile has Vulkan/OpenGL present method = Prefer layered on DXGI swapchain.");
    }
    }
    if (anyVk && g_app.vk.reshadeLayer)
    {
        ImGui::Checkbox("Vulkan games: turn on ReShade (the BFI Presenter settings window in the game)", &rsVk);
        Tooltip("Writes a ReShade.ini next to the game's exe, so ReShade's Vulkan layer loads there. Without it, settings are "
                "changed in BFIPresenter.ini (picked up while the game runs) and with the hotkeys. Skipped for games the "
                "tested list runs without ReShade (DOOM Eternal).");
    }
    int fxGames = 0;
    for (auto *g : list) if (g->route != Route::Vulkan || g->reshadeVkIni || (rsVk && g_app.vk.reshadeLayer)) fxGames++;
    int fxMask = 0;
    if (fxGames)
    {
        ImGui::Spacing();
        ImGui::TextUnformatted("Also add to ReShade (downloaded from GitHub):");
        for (int i = 0; i < kEffects; i++)
        {
            const Game *one = list.size() == 1 ? list[0] : nullptr;
            const std::string now = LatestEffect(i);
            std::string l = std::string(kEffect[i].name) + ": " + kEffect[i].what;
            if (one && !one->fx[i].path.empty())
                l = std::string(kEffect[i].name) + ": " + (one->fx[i].version == "?" ? "a copy is there" : "v" + one->fx[i].version + " is there") +
                    (EffectOutdated(*one, i) ? ", update to v" + now : "");
            ImGui::Checkbox((l + "###fx" + std::to_string(i)).c_str(), &fx[i]);
            if (fx[i]) fxMask |= 1 << i;
            Tooltip(i == 0 ? "A ReShade shader by the maker of BFI Presenter. It is copied into ReShade's shader folder and not switched on: tick it in "
                             "ReShade's list in the game (Home key). Your presets and settings stay; a file it replaces is backed up."
                           : "A ReShade shader by the maker of BFI Presenter, for use alone or together with CRT-Standalone. Copied and not switched on: "
                             "tick it in ReShade's list in the game (Home key). Your presets and settings stay; a file it replaces is backed up.");
        }
    }
    ImGui::Spacing();
    ImGui::Checkbox("Ask every time", &askAgain);
    Tooltip("Off: the NVIDIA choices above are used for every install without asking, and shaders are added from the game's own page "
            "(Shaders). Turn it back on under Libraries...");
    ImGui::Separator();
    ImGui::BeginDisabled(fxMask && g_app.busy);            // (the download waits for the one running)
    const bool go = ImGui::Button("Install");
    ImGui::EndDisabled();
    if (go)
    {
        if (g_app.nvOk)
        {
            SaveSetting(L"NvGsyncOff", gs ? L"1" : L"0");
            SaveSetting(L"NvVsyncOn", vs ? L"1" : L"0");
            SaveSetting(L"NvPowerMax", pw ? L"1" : L"0");
        }
        if (g_app.nvOk && anyGl) SaveSetting(L"NvGlLayered", gl ? L"1" : L"0");
        SaveSetting(L"NvAskOnInstall", askAgain ? L"1" : L"0");
        ImGui::CloseCurrentPopup();
        const bool nv = g_app.nvOk, a = nv && gs, b = nv && vs, c = nv && anyGl && gl, d = anyVk && g_app.vk.reshadeLayer && rsVk, e = nv && pw;
        if (!fxMask) RunInstall(list, a, b, c, d, e);
        else
        {
            const std::vector<std::wstring> roots = g_app.instPending;
            StartEffects(fxMask, [roots, a, b, c, d, e, fxMask](const std::string &err) {
                std::vector<Game *> l;
                for (auto &r : roots) for (auto &g : g_app.games) if (g.root == r) l.push_back(&g);
                if (!l.empty()) RunInstall(l, a, b, c, d, e, err.empty() ? fxMask : 0, err);   // (without the shaders if GitHub can't be reached)
            });
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

static float LabeledW(const char *l, float comboW) { return ImGui::CalcTextSize(l).x + ImGui::GetStyle().ItemSpacing.x + comboW; }

static void DrawBatch()
{
    std::vector<Game *> sel;
    for (auto &g : g_app.games) if (g_app.picked.count(g.root)) sel.push_back(&g);
    int nInst = 0, nRem = 0;
    std::vector<Game *> reinst;   // up to date: Reinstall overwrites them with the picked release (Vulkan: the layer is shared)
    for (auto *g : sel)
    {
        if (BatchSkip(*g).empty()) nInst++;
        if (!g->addonPath.empty() || g->ini || !g->shaderPath.empty()) nRem++;
        if (StatusOf(*g) == St::Installed && g->route != Route::Vulkan && CanInstall(*g)) reinst.push_back(g);
    }

    ImGui::Text("%d games ticked", (int)sel.size());
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear")) { g_app.picked.clear(); return; }
    ImGui::Spacing();
    char lbl[64];
    snprintf(lbl, 64, "Install / update (%d)", nInst);
    ImGui::BeginDisabled(nInst == 0 || g_app.busy);
    if (ImGui::Button(lbl))
    {
        std::vector<Game *> todo;
        for (auto *g : sel) if (BatchSkip(*g).empty()) todo.push_back(g);
        RequestInstall(todo);
    }
    ImGui::EndDisabled();
    snprintf(lbl, 64, "Reinstall (%d)", (int)reinst.size());
    SameLineIfFits(ButtonW(lbl));
    ImGui::BeginDisabled(reinst.empty() || g_app.busy);
    if (ImGui::Button(lbl)) ImGui::OpenPopup("Reinstall ticked");
    ImGui::EndDisabled();
    Tooltip("Copies the picked release over BFI Presenter in the ticked games that already have this version "
            "(e.g. after testing builds with the same number). Asks first.");
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 34, 0), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Reinstall ticked", nullptr, ImGuiWindowFlags_NoSavedSettings))
    {
        ImGui::TextWrapped("Overwrite BFI Presenter in %d game%s with the files from the picked release (DX add-on v%s)?",
                           (int)reinst.size(), reinst.size() == 1 ? "" : "s", g_app.src.dxVersion.c_str());
        int shown = 0;
        for (auto *g : reinst)
        {
            if (++shown > 12) { ImGui::TextColored(kGrey, "  ... and %d more", (int)reinst.size() - 12); break; }
            ImGui::Text("  %s", g->name.c_str());
            ImGui::SameLine();
            ImGui::TextColored(kGrey, "(%s)", g->route == Route::Shader ? ("shader " + g->shaderVersion).c_str() : g->addonVersion.c_str());
        }
        ImGui::Spacing();
        ImGui::TextColored(kGrey, "Each game's BFIPresenter.ini is kept. Replaced files are backed up; Undo last change in a game puts them back.");
        ImGui::Separator();
        if (ImGui::Button("Reinstall"))
        {
            ImGui::CloseCurrentPopup();
            RequestInstall(reinst);
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    snprintf(lbl, 64, "Remove (%d)", nRem);
    SameLineIfFits(ButtonW(lbl));
    ImGui::BeginDisabled(nRem == 0 || g_app.busy);
    if (ImGui::Button(lbl)) ImGui::OpenPopup("Remove ticked");
    ImGui::EndDisabled();
    SameLineIfFits(ImGui::GetFrameHeight() + ButtonW("Remove deletes the ini too"));
    ImGui::Checkbox("Remove deletes the ini too", &g_app.removeIni);
    if (ImGui::BeginPopupModal("Remove ticked", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
    {
        ImGui::Text("Remove BFI Presenter from %d games%s?", nRem, g_app.removeIni ? ", with their BFIPresenter.ini" : "");
        ImGui::TextColored(kGrey, "Every removed file is backed up; Undo last change in each game puts it back.");
        if (ImGui::Button("Remove"))
        {
            std::vector<std::wstring> roots;
            for (auto *g : sel) if (!g->addonPath.empty() || g->ini || !g->shaderPath.empty()) roots.push_back(g->root);
            bool alsoIni = g_app.removeIni;
            ImGui::CloseCurrentPopup();
            StartJob("Removing BFI Presenter from " + std::to_string(roots.size()) + " games...", roots,
                     [alsoIni](Game &g, Job &) { return Remove(g, alsoIni); },
                     [](Job &j) { g_app.SetMsg(JobSummary(j, "Removed from"), j.fail != 0); });
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // ReShade for the ticked games that use the add-on
    {
        std::vector<std::wstring> need, change;
        for (auto *g : sel)
            if (UsesReShadeRoute(g->route))
            {
                if (!g->reshade) need.push_back(g->root);
                else if (CompareVersions(g->reshadeDll.version, g_app.rsVersion) != 0) change.push_back(g->root);
            }
        ImGui::Spacing();
        ReShadeVersionCombo(ImGui::GetFontSize() * 11);
        snprintf(lbl, 64, "Install ReShade (%d)", (int)need.size());
        SameLineIfFits(ButtonW(lbl));
        ImGui::BeginDisabled(need.empty() || g_app.busy || g_app.rsVersion.empty());
        if (ImGui::Button(lbl)) RequestReShade(g_app.rsVersion, need);
        ImGui::EndDisabled();
        Tooltip("Installs the chosen ReShade version in the ticked games that don't have ReShade yet.");
        snprintf(lbl, 64, "Change version (%d)", (int)change.size());
        SameLineIfFits(ButtonW(lbl));
        ImGui::BeginDisabled(change.empty() || g_app.busy || g_app.rsVersion.empty());
        if (ImGui::Button(lbl)) StartReShade(g_app.rsVersion, change);
        ImGui::EndDisabled();
        Tooltip("Switches the ticked games that have another ReShade version to the chosen one (backed up first).");
    }

    // NVIDIA settings for the ticked games
    if (g_app.nvOk)
    {
        static int gi = 2, vi = 2, pi = 0;
        const char *gItems[] = { "leave", "use global", "on", "off (fixed refresh)" };
        const char *vItems[] = { "leave", "use global", "3D application setting", "force on" };
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(kGrey, "G-SYNC");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8);
        ImGui::Combo("##bg", &gi, gItems, 4);
        const float fs = ImGui::GetFontSize();
        SameLineIfFits(LabeledW("VSync", fs * 9));
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(kGrey, "VSync");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(fs * 9);
        ImGui::Combo("##bv", &vi, vItems, 4);
        const char *pItems[] = { "leave", "use global", "prefer maximum performance", "normal" };
        SameLineIfFits(LabeledW("Power", fs * 11));
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(kGrey, "Power");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(fs * 11);
        ImGui::Combo("##bp", &pi, pItems, 4);
        Tooltip("NVIDIA's power management mode for the ticked games. Prefer maximum performance keeps the card's clocks up "
                "between frames, so a refresh isn't held up while it ramps back up.");
        snprintf(lbl, 64, "Apply (%d)", (int)sel.size());
        SameLineIfFits(ButtonW(lbl));
        ImGui::BeginDisabled(gi == 0 && vi == 0 && pi == 0);
        if (ImGui::Button(lbl))
        {
            long long vrr = gi == 0 ? -2 : gi == 1 ? -1 : gi == 2 ? kVrrAllow : kVrrForceOff;
            long long vs = vi == 0 ? -2 : vi == 1 ? -1 : vi == 2 ? kVsyncApp : kVsyncForceOn;
            long long pw = pi == 0 ? -2 : pi == 1 ? -1 : pi == 2 ? kPowerMax : kPowerOptimal;
            int ok = 0, fail = 0;
            std::string firstErr;
            for (auto *g : sel)
            {
                if (g->exe.empty()) continue;
                std::string e = NvWrite(g->exe, W(g->name), vrr, vs, -2, pw);
                if (e.empty()) ok++; else { fail++; if (firstErr.empty()) firstErr = e; }
                if (fail && NvNeedsAdmin(firstErr)) break;
            }
            std::vector<Game> copy;
            for (auto *g : sel) copy.push_back(*g);
            NvFill(copy);
            for (size_t k = 0; k < sel.size(); k++) *sel[k] = copy[k];
            g_app.SetMsg("NVIDIA settings changed for " + std::to_string(ok) + " game" + (ok == 1 ? "" : "s") +
                         (fail ? ". " + firstErr : "."), fail != 0);
            if (fail && NvNeedsAdmin(firstErr)) g_app.needAdmin = true;
        }
        ImGui::EndDisabled();
    }
    ImGui::Separator();
    if (ImGui::BeginTable("batch", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0, 0)))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Game", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("Install as", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn("Install / update", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableHeadersRow();
        for (auto *g : sel)
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::TextUnformatted(g->name.c_str());
            ImGui::TableNextColumn(); ImGui::TextColored(kGrey, "%s", RouteText(g->route));
            ImGui::TableNextColumn();
            std::string skip = BatchSkip(*g);
            if (skip.empty()) ImGui::TextColored(kGreen, StatusOf(*g) == St::NotInstalled ? "install" : "update");
            else if (skip == "up to date") ImGui::TextColored(kGrey, "up to date%s", g->route != Route::Vulkan && CanInstall(*g) ? " (Reinstall)" : "");
            else ImGui::TextColored(kOrange, "skip: %s", skip.c_str());
        }
        ImGui::EndTable();
    }
}

static void RestartAsAdmin()
{
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    if ((INT_PTR)ShellExecuteW(nullptr, L"runas", self, nullptr, nullptr, SW_SHOWNORMAL) > 32) PostQuitMessage(0);
}

// The ReShade version used for installs (newest by default); shared by the detail pane and the batch pane.
static void ReShadeVersionCombo(float width)
{
    std::vector<std::string> list;
    {
        std::lock_guard<std::mutex> l(g_app.lock);
        list = g_app.rsVersions;
    }
    for (auto &v : CachedReShadeVersions()) if (std::find(list.begin(), list.end(), v) == list.end()) list.push_back(v);
    std::sort(list.begin(), list.end(), [](const std::string &a, const std::string &b) { return CompareVersions(a, b) > 0; });
    if (g_app.rsVersion.empty())
    {
        std::string saved = U8(LoadSetting(L"ReShadeVersion", L""));
        g_app.rsVersion = !saved.empty() ? saved : (list.empty() ? "" : list[0]);
    }
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo("##rsver", g_app.rsVersion.empty() ? "no versions" : ("ReShade " + g_app.rsVersion).c_str()))
    {
        for (size_t i = 0; i < list.size(); i++)
        {
            std::string label = list[i] + (i == 0 ? "  (newest)" : "");
            if (ImGui::Selectable(label.c_str(), list[i] == g_app.rsVersion))
            {
                g_app.rsVersion = list[i];
                SaveSetting(L"ReShadeVersion", W(list[i]));
            }
        }
        ImGui::EndCombo();
    }
    Tooltip("ReShade version to install (the build with full add-on support, downloaded from reshade.me). "
            "Some games only start with an older one. Direct3D 9 games need 6.8 or newer for BFI Presenter.");
}

// A note with optional links written as [label](url): plain notes wrap as usual; with a link the words are laid out
// one by one so the link sits in the running text and opens in the browser.
static void NoteText(const std::string &n)
{
    if (n.find("](") == std::string::npos)
    {
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(n.c_str());
        ImGui::PopTextWrapPos();
        return;
    }
    struct Word { std::string t, url; };
    std::vector<Word> words;
    auto addWords = [&](const std::string &s, const std::string &url) {
        size_t a = 0;
        while (a < s.size())
        {
            while (a < s.size() && s[a] == ' ') a++;
            size_t b = s.find(' ', a);
            if (b == std::string::npos) b = s.size();
            if (b > a) words.push_back({ s.substr(a, b - a), url });
            a = b;
        }
    };
    for (size_t p = 0; p < n.size();)
    {
        size_t lb = n.find('[', p), mid = lb == std::string::npos ? lb : n.find("](", lb);
        size_t rp = mid == std::string::npos ? mid : n.find(')', mid);
        if (rp == std::string::npos) { addWords(n.substr(p), ""); break; }
        addWords(n.substr(p, lb - p), "");
        addWords(n.substr(lb + 1, mid - lb - 1), n.substr(mid + 2, rp - mid - 2));
        p = rp + 1;
        // punctuation right after a link ("...converter).") sticks to its last word
        if (p < n.size() && n[p] != ' ' && !words.empty())
        {
            size_t e = n.find(' ', p);
            if (e == std::string::npos) e = n.size();
            words.push_back({ n.substr(p, e - p), "" });
            words.back().t = "\x01" + words.back().t;      // marks: no space before it
            p = e;
        }
    }
    const float x0 = ImGui::GetCursorPosX(), right = ImGui::GetWindowContentRegionMax().x, sp = ImGui::CalcTextSize(" ").x;
    float x = x0;
    for (size_t i = 0; i < words.size(); i++)
    {
        bool glue = !words[i].t.empty() && words[i].t[0] == '\x01';
        const std::string t = glue ? words[i].t.substr(1) : words[i].t;
        const float w = ImGui::CalcTextSize(t.c_str()).x;
        if (i > 0)
        {
            const float gap = glue ? 0.0f : sp;
            if (x + gap + w > right) { ImGui::SetCursorPosX(x0); x = x0; }   // new line, at the note's indent
            else { ImGui::SameLine(0, gap); x += gap; }
        }
        if (words[i].url.empty()) ImGui::TextUnformatted(t.c_str());
        else
        {
            ImGui::PushID((int)i);
            if (ImGui::TextLink(t.c_str())) ShellExecuteW(nullptr, L"open", W(words[i].url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            ImGui::PopID();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", words[i].url.c_str());
        }
        x += w;
    }
}

static void NvidiaControls(Game &g, float lab)
{
    if (!g_app.nvOk) { ImGui::TextColored(kGrey, "NVIDIA"); ImGui::SameLine(lab); ImGui::TextColored(kGrey, "no NVIDIA driver found"); return; }
    ImGui::TextColored(kGrey, "NVIDIA profile"); ImGui::SameLine(lab);
    if (!g.nvProfile.empty()) ImGui::TextUnformatted(U8(g.nvProfile).c_str());
    else ImGui::TextColored(kGrey, "none yet (made on the first change, named after the game)");

    const char *gItems[] = { "Use global setting", "On (G-SYNC allowed)", "Off (fixed refresh)" };
    int gi = !g.nvVrrOwn ? 0 : (g.nvVrr == kVrrForceOff || g.nvVrr == kVrrFixedRefresh || g.nvVrr == 2) ? 2 : 1;
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(kGrey, "G-SYNC"); ImGui::SameLine(lab);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11);
    if (ImGui::Combo("##gsync", &gi, gItems, 3))
    {
        std::string e = NvSet(g, gi == 0 ? -1 : gi == 1 ? kVrrAllow : kVrrForceOff, -2);
        if (e.empty()) g_app.SetMsg("G-SYNC for " + g.name + ": " + std::string(gItems[gi]) + ".", false);
        else { g_app.SetMsg(e, true); g_app.needAdmin = NvNeedsAdmin(e); }
    }
    ImGui::SameLine();
    ImGui::TextColored(kGrey, "now: %s%s", VrrText(g.nvVrr).c_str(), g.nvVrrOwn ? "" : " (global)");

    const char *vItems[] = { "Use global setting", "Use the 3D application setting", "Force on", "Force off", "Fast Sync" };
    const long long vVals[] = { -1, kVsyncApp, kVsyncForceOn, kVsyncForceOff, kVsyncFast };
    int vi = 0;
    if (g.nvVsyncOwn) for (int k = 1; k < 5; k++) if (g.nvVsync == vVals[k]) vi = k;
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(kGrey, "Vertical Sync"); ImGui::SameLine(lab);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11);
    if (ImGui::Combo("##vsync", &vi, vItems, 5))
    {
        std::string e = NvSet(g, -2, vVals[vi]);
        if (e.empty()) g_app.SetMsg("Vertical Sync for " + g.name + ": " + std::string(vItems[vi]) + ".", false);
        else { g_app.SetMsg(e, true); g_app.needAdmin = NvNeedsAdmin(e); }
    }
    ImGui::SameLine();
    ImGui::TextColored(g.nvVsync == kVsyncForceOff || g.nvVsync == kVsyncFast ? kRed : kGrey, "now: %s%s",
                       VsyncText(g.nvVsync).c_str(), g.nvVsyncOwn ? "" : " (global)");
    if (g.nvVsync == kVsyncForceOff || g.nvVsync == kVsyncFast)
    {
        ImGui::TextColored(kYellow, "  *"); ImGui::SameLine(lab);
        ImGui::TextWrapped("Force off and Fast Sync break the strobe's cadence: use the 3D application setting or Force on.");
    }
    {
        const char *pItems[] = { "Use global setting", "Prefer maximum performance", "Normal" };
        int pi = !g.nvPowerOwn ? 0 : g.nvPower == kPowerMax ? 1 : 2;
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(kGrey, "Power"); ImGui::SameLine(lab);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11);
        if (ImGui::Combo("##power", &pi, pItems, 3))
        {
            std::string e = NvSet(g, -2, -2, -2, pi == 0 ? -1 : pi == 1 ? kPowerMax : kPowerOptimal);
            if (e.empty()) g_app.SetMsg("Power management for " + g.name + ": " + std::string(pItems[pi]) + ".", false);
            else { g_app.SetMsg(e, true); g_app.needAdmin = NvNeedsAdmin(e); }
        }
        Tooltip("NVIDIA's power management mode for this game. Prefer maximum performance keeps the card's clocks up between "
                "frames, so a refresh isn't held up while it ramps back up (the per-game equivalent of a performance mode).");
        ImGui::SameLine();
        ImGui::TextColored(g.nvPower == kPowerMax ? kGreen : kGrey, "now: %s%s", PowerText(g.nvPower).c_str(), g.nvPowerOwn ? "" : " (global)");
    }
    if (!(g.apis & ApiGL)) return;
    const char *oItems[] = { "Use global setting", "Auto", "Prefer layered on DXGI swapchain", "Prefer native" };
    const long long oVals[] = { -1, kGlPresentAuto, kGlPresentLayered, kGlPresentNative };
    int oi = 0;
    if (g.nvGlOwn) for (int k = 1; k < 4; k++) if (g.nvGl == oVals[k]) oi = k;
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(kGrey, "OpenGL"); ImGui::SameLine(lab);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11);
    if (ImGui::Combo("##glpresent", &oi, oItems, 4))
    {
        std::string e = NvSet(g, -2, -2, oVals[oi]);
        if (e.empty()) g_app.SetMsg("Vulkan/OpenGL present method for " + g.name + ": " + std::string(oItems[oi]) + ".", false);
        else { g_app.SetMsg(e, true); g_app.needAdmin = NvNeedsAdmin(e); }
    }
    Tooltip("NVIDIA's Vulkan/OpenGL present method. Older OpenGL games (Need for Speed: Porsche Unleashed, DOOM 3 BFG) "
            "block the presenter until it is Prefer layered on DXGI swapchain.");
    ImGui::SameLine();
    ImGui::TextColored(g.nvGl == kGlPresentLayered ? kGreen : kGrey, "now: %s%s", GlPresentText(g.nvGl).c_str(), g.nvGlOwn ? "" : " (global)");
}

static void DrawDetail(HWND)
{
    if (g_app.picked.size() > 1) { DrawBatch(); return; }
    if (g_app.sel < 0 || g_app.sel >= (int)g_app.games.size())
    {
        ImGui::TextColored(kGrey, "Select a game to see what it needs and to install, update or remove BFI Presenter.");
        return;
    }
    Game &g = g_app.games[g_app.sel];
    float lab = ImGui::CalcTextSize("NVIDIA profile").x + ImGui::GetFontSize() * 1.2f;   // the longest label
    ImGui::Text("%s", g.name.c_str());
    ImGui::SameLine();
    ImGui::TextColored(kGrey, "(%s)", g.store.c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton("Open folder")) OpenInExplorer(g.exe.empty() ? g.root : g.exe, !g.exe.empty());
    if (OnlineRisk(g))
        WarnWrapped("Online game (%s): ReShade with add-ons can count as cheating here, and playing online with it can get "
                    "your account banned. Install at your own discretion.", RiskWhy(g).c_str());
    ImGui::Spacing();
    DrawActions(g);
    ImGui::Separator();

    // exe
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(kGrey, "Executable"); ImGui::SameLine(lab);
    ImGui::SetNextItemWidth(-1);
    std::string cur = g.exe.empty() ? std::string("(none)") : U8(g.exe.substr(std::min(g.root.size() + 1, g.exe.size())));
    if (ImGui::BeginCombo("##exe", cur.c_str()))
    {
        for (auto &e : g.exes)
        {
            std::string n = U8(e.substr(std::min(g.root.size() + 1, e.size())));
            if (ImGui::Selectable(n.c_str(), e == g.exe))
            {
                g.exe = e;
                g.exeOverride = e != g.exes[0];
                SaveExeOverride(g.root, g.exeOverride ? e : L"");
                Detect(g);
            }
        }
        ImGui::EndCombo();
    }

    // route
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(kGrey, "Install as"); ImGui::SameLine(lab);
    {
        const char *items[] = { "Automatic", "DX add-on", "Vulkan layer", "BFI shader" };
        std::wstring key = RouteKey(g.root);
        std::wstring v = LoadSetting(key.c_str(), L"");
        int r = v == L"dx" ? 1 : v == L"vulkan" ? 2 : v == L"shader" ? 3 : 0;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10);
        if (ImGui::Combo("##route", &r, items, 4))
        {
            SaveSetting(key.c_str(), r == 1 ? L"dx" : r == 2 ? L"vulkan" : r == 3 ? L"shader" : L"");
            Detect(g);
        }
        Tooltip("BFI shader: the strobe as a ReShade effect, clocked by the game's own frames. Only for games that hold a "
                "rock-steady frame rate equal to the refresh rate and whose engine stutters with the presenter, "
                "or that reach it only with NVIDIA Smooth Motion, which the presenter can't use (Blasphemous). Everywhere else the DX add-on is better: "
                "with the shader a late frame flashes.");
        ImGui::SameLine();
        ImGui::TextColored(kAccent, "%s", RouteText(g.route));
    }

    // API sources
    ImGui::TextColored(kGrey, "Graphics API"); ImGui::SameLine(lab);
    {
        std::string t;
        if (g.pcgwKnown && !g.pcgwText.empty()) t = "PCGamingWiki: " + g.pcgwText;
        if (g.exeApis) t += (t.empty() ? "" : "   |   ") + std::string("executable: ") + ApiText(g.exeApis);
        if (t.empty()) t = "unknown";
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(t.c_str());
        ImGui::PopTextWrapPos();
    }

    // HDR
    ImGui::TextColored(kGrey, "HDR"); ImGui::SameLine(lab);
    {
        const int h = g.pcgwKnown ? g.pcgwHdr : HdrUnknown;
        const char *t = h == HdrNative ? "native (PCGamingWiki): the game outputs HDR itself"
                      : h == HdrNone ? "SDR only (PCGamingWiki): with Windows HDR on, BFI Presenter's SDR to HDR gives the lit refresh headroom"
                      : h == HdrLimited ? "limited (PCGamingWiki): HDR with caveats, see the game's page"
                      : h == HdrMod ? "SDR, a mod or fix adds HDR (PCGamingWiki); with one installed, SDR to HDR stays off by itself"
                      : h == HdrNa ? "n/a (PCGamingWiki)"
                      : "unknown: not on PCGamingWiki, or its page doesn't say";
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(t);
        if (!g.hdrMods.empty())
            ImGui::Text("HDR mods: %s. With one installed, BFI Presenter's SDR to HDR stays off by itself.", g.hdrMods.c_str());
        ImGui::PopTextWrapPos();
    }

    // ReShade / other
    ImGui::TextColored(kGrey, "ReShade"); ImGui::SameLine(lab);
    if (g.reshade) ImGui::Text("%s  (%s)", g.reshadeDll.version.c_str(), U8(g.reshadeDll.path.substr(g.reshadeDll.path.find_last_of(L'\\') + 1)).c_str());
    else if (g.route == Route::Vulkan)
    {
        ImGui::PushTextWrapPos(0);
        if (!g_app.vk.reshadeLayer)
            ImGui::TextColored(kGrey, "not installed. Optional: ReShade gives the BFI Presenter settings window in the game. Run ReShade's "
                                      "setup once with its Vulkan option (for any game); then it can be turned on here per game.");
        else
        {
            ImGui::Text("%s", g.reshadeVkIni ? "on (ReShade's Vulkan layer, ReShade.ini next to the exe)" : "off for this game (ReShade's Vulkan layer is installed)");
            ImGui::SameLine();
            if (ImGui::SmallButton(g.reshadeVkIni ? "Turn off##rsvk" : "Turn on##rsvk"))
            {
                std::string note, e = SetReShadeVulkan(g, !g.reshadeVkIni, &note);
                if (e.empty()) g_app.SetMsg(std::string("ReShade ") + (g.reshadeVkIni ? "on" : "off") + " in " + g.name + "." + (note.empty() ? "" : " " + note), false);
                else g_app.SetMsg(e, true);
            }
            Tooltip("Vulkan games use ReShade's system-wide Vulkan layer, which loads in a game that has a ReShade.ini next to its exe. "
                    "Turn on writes that file (and, with administrator rights, lists the game in ReShade's own setup); Turn off removes it (backed up, Undo works). "
                    "With ReShade on, the BFI Presenter (Vulkan) tab in its overlay changes the settings live.");
        }
        ImGui::PopTextWrapPos();
    }
    else ImGui::TextColored(kOrange, "not found next to the executable");
    if (UsesReShadeRoute(g.route))
    {
        ImGui::Dummy(ImVec2(lab - ImGui::GetStyle().ItemSpacing.x, 0)); ImGui::SameLine(lab);
        ReShadeVersionCombo(ImGui::GetFontSize() * 11);
        ImGui::SameLine();
        bool same = g.reshade && CompareVersions(g.reshadeDll.version, g_app.rsVersion) == 0;
        std::string b = g.reshade ? (same ? "Reinstall ReShade" : "Change to " + g_app.rsVersion) : "Install ReShade";
        b += "##reshade";
        ImGui::BeginDisabled(g_app.busy || g_app.rsVersion.empty());
        if (ImGui::Button(b.c_str())) RequestReShade(g_app.rsVersion, { g.root });
        ImGui::EndDisabled();
        Tooltip(g.reshade ? "Replaces the ReShade DLL with the chosen version, keeping its name. The old one is backed up (Undo last change)."
                          : "Downloads ReShade with add-on support from reshade.me and puts it next to the game's exe "
                            "(dxgi.dll; d3d9.dll or opengl32.dll for those games; ReShade64.dll next to OptiScaler).");
    }
    // the CRT and film shaders
    if (EffectsPossible(g))
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(kGrey, "Shaders"); ImGui::SameLine(lab);
        for (int i = 0; i < kEffects; i++)
        {
            if (i) { ImGui::Dummy(ImVec2(lab - ImGui::GetStyle().ItemSpacing.x, 0)); ImGui::SameLine(lab); }
            const bool have = !g.fx[i].path.empty(), old = EffectOutdated(g, i);
            ImGui::AlignTextToFramePadding();
            if (have) ImGui::Text("%s %s", kEffect[i].name, g.fx[i].version == "?" ? "(version unknown)" : ("v" + g.fx[i].version).c_str());
            else ImGui::TextColored(kGrey, "%s: not installed", kEffect[i].name);
            const std::string id = "##fx" + std::to_string(i);
            const std::wstring root = g.root;
            bool gone = false;
            ImGui::BeginDisabled(g_app.busy);
            if (!have || old)
            {
                ImGui::SameLine();
                if (ImGui::SmallButton(((have ? "Update to v" + LatestEffect(i) : std::string("Add")) + id).c_str()))
                    StartEffects(1 << i, [root, i](const std::string &err) {
                        for (auto &x : g_app.games)
                            if (x.root == root)
                            {
                                const std::string e = err.empty() ? InstallEffects(x, 1 << i) : err;
                                g_app.SetMsg(e.empty() ? std::string(kEffect[i].name) + " v" + x.fx[i].version + " is in " + x.name +
                                                         ". Turn it on in ReShade's list in the game (Home key)." : e, !e.empty());
                                break;
                            }
                    });
                Tooltip("Downloaded from GitHub and copied into ReShade's shader folder. Presets and settings stay; a replaced file is backed up (Undo last change).");
            }
            if (have)
            {
                ImGui::SameLine();
                if (ImGui::SmallButton(("Remove" + id).c_str())) { DoAction(std::string(kEffect[i].name) + " removed from " + g.name, RemoveEffect(g, i)); gone = true; }
            }
            ImGui::EndDisabled();
            if (gone) break;
        }
    }
    // REFramework: RE Engine games only
    if (g.reEngine && UsesReShadeRoute(g.route))
    {
        ImGui::TextColored(kGrey, "REFramework"); ImGui::SameLine(lab);
        if (g.reframework) ImGui::Text("%s", g.reframeworkVersion.empty() ? "installed (dinput8.dll)" : (g.reframeworkVersion + "  (dinput8.dll)").c_str());
        else if (!g.dinput8Other.empty()) ImGui::TextColored(kOrange, "dinput8.dll belongs to %s", g.dinput8Other.c_str());
        else ImGui::TextColored(g.reshade ? kYellow : kGrey, "not installed");
        ImGui::SameLine();
        ImGui::BeginDisabled(g_app.busy || !g.dinput8Other.empty() || g.bits == 32);
        if (ImGui::Button(g.reframework ? "Update to the latest nightly##ref" : "Install the latest nightly##ref")) StartREFramework({ g.root });
        ImGui::EndDisabled();
        Tooltip("RE Engine games (Resident Evil, Monster Hunter, Dragon's Dogma 2, Onimusha, Pragmata, ...): ReShade there usually needs "
                "REFramework, or the game crashes at start or ReShade's overlay never shows -- then BFI Presenter can't start either.\n"
                "Downloads the latest nightly build (REFramework.zip from praydog/REFramework-nightly, for every supported RE Engine game) "
                "and puts its dinput8.dll next to the game's exe; an older one is backed up first (Undo last change).\n"
                "Optional: if ReShade already works in this game, there's no need for it.");
    }
    std::string extra;
    if (g.optiscaler) extra += "OptiScaler  ";
    if (g.dxvk) extra += "DXVK  ";
    if (g.dgvoodoo) extra += "dgVoodoo  ";
    if (g.specialK) extra += "Special K  ";
    if (!extra.empty()) { ImGui::TextColored(kGrey, "Also found"); ImGui::SameLine(lab); ImGui::Text("%s", extra.c_str()); }
    ImGui::TextColored(kGrey, "BFI Presenter"); ImGui::SameLine(lab);
    if (g.route == Route::Vulkan) ImGui::Text(g.ini ? "BFIPresenter.ini present (the Vulkan layer is active in this game)" : "no BFIPresenter.ini next to the exe");
    else if (g.route == Route::Shader)
    {
        ImGui::PushTextWrapPos(0);
        if (g.shaderPath.empty()) ImGui::TextColored(kGrey, "shader not installed");
        else ImGui::Text("shader v%s, %s", g.shaderVersion.c_str(), g.shaderOn ? "on in the ReShade preset (last in the list)" : "installed but off in the ReShade preset");
        if (!g.addonPath.empty()) ImGui::TextColored(kOrange, "The add-on is installed too: installing the shader removes it (never use both).");
        ImGui::PopTextWrapPos();
    }
    else if (!g.addonPath.empty()) ImGui::Text("v%s  %s", g.addonVersion.c_str(), g.ini ? "(with BFIPresenter.ini)" : "");
    else ImGui::TextColored(kGrey, "not installed");
    if (!g.tested.empty())
    {
        ImGui::TextColored(kGrey, "Tested"); ImGui::SameLine(lab);
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(g.tested.c_str());
        ImGui::PopTextWrapPos();
    }
    if (g.route == Route::Addon64 || g.route == Route::Addon32)
    {
        ImGui::TextColored(kGrey, "Start BFI"); ImGui::SameLine(lab);
        bool on = g.selfResize >= 1;
        if (ImGui::Checkbox("Resize the game's swap chain##selfresize", &on))
        {
            std::string e = SetPresenterResize(g, on);
            if (!e.empty()) { g_app.msg = e; g_app.msgErr = true; }
            Detect(g);
        }
        Tooltip("PresenterResize in this game's BFIPresenter.ini. BFI starts inside the game's first resize of its swap chain;\n"
                "a few games never do one on their own (Hades II, Wreckfest 2, Pragmata), and BFI waits until you change\n"
                "resolution or display mode. With this on, the presenter does that resize itself once the game runs steadily.\n"
                "Only on the game's first swap chain (also on one the game recreates where the tested list says so:\n"
                "PresenterResize=2). Off by default; set by itself for games the tested list names.");
        if (g.selfResizeRecommended)
        {
            ImGui::SameLine();
            const bool ok = g.selfResize == g.selfResizeValue || (g.selfResize >= 1 && g.selfResizeValue == 1);
            ImGui::TextColored(ok ? kGrey : kYellow, ok ? "(recommended for this game)" : "(recommended for this game: BFI won't start without it)");
        }
    }
    if (g.shaderRecommended && g.route != Route::Shader)
    {
        ImGui::TextColored(kYellow, "  *"); ImGui::SameLine(lab);
        ImGui::PushTextWrapPos(0);
        ImGui::TextWrapped("The tested-games list recommends the BFI shader for this game: Install as -> BFI shader.");
        ImGui::PopTextWrapPos();
    }
    ImGui::Spacing();
    NvidiaControls(g, lab);
    ImGui::Spacing();
    for (size_t i = 0; i < g.notes.size(); i++)
    {
        ImGui::TextColored(kYellow, "  *"); ImGui::SameLine(lab);
        ImGui::PushID((int)i);
        NoteText(g.notes[i]);
        ImGui::PopID();
    }

}

static void DrawLibraries(HWND hwnd)
{
    static bool open = false;
    if (g_app.showLibraries)
    {
        g_app.showLibraries = false;
        g_app.libs = FindLibraries();
        ImGui::OpenPopup("Libraries");
        open = true;
    }
    ImVec2 c = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(c, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 42, 0), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Libraries", &open, ImGuiWindowFlags_NoSavedSettings)) return;
    ScanOptions &o = g_app.opt;
    LibraryInfo &li = g_app.libs;
    ImGui::TextWrapped("Choose where to look for games, then Scan. The list is kept, so this is needed only once and when "
                       "you install games somewhere new.");
    ImGui::Spacing();
    auto lib = [](const char *name, bool *on, bool found, const std::string &text, const std::vector<std::string> *paths = nullptr) {
        ImGui::BeginDisabled(!found);
        if (!found) *on = false;
        ImGui::Checkbox(name, on);
        ImGui::EndDisabled();
        ImGui::SameLine(ImGui::GetFontSize() * 9);
        ImGui::TextColored(found ? kGrey : ImVec4(0.45f, 0.45f, 0.48f, 1), "%s", text.c_str());
        if (paths && paths->size() > 1 && ImGui::IsItemHovered())
        {
            ImGui::BeginTooltip();
            ImGui::TextUnformatted("Libraries:");
            for (auto &p : *paths) ImGui::Text("  %s", p.c_str());
            ImGui::EndTooltip();
        }
    };
    lib("Steam", &o.steam, li.steam, li.steamText, &li.steamLibs);
    lib("Epic Games", &o.epic, li.epic, li.epicText);
    lib("GOG", &o.gog, li.gog, li.gogText);
    lib("Xbox", &o.xbox, li.xbox, li.xboxText);
    lib("Battle.net", &o.bnet, li.bnet, li.bnetText);
    ImGui::Checkbox("Leave out VR-only games", &o.skipVr);
    Tooltip("Games that play only in a VR headset (Steam's own flag; elsewhere a title with \"VR\" in it). BFI Presenter "
            "strobes a monitor or TV, so it can't help there. Games with an optional VR mode stay in the list.");
    {
        bool pw = LoadSetting(L"PCGamingWiki", L"1") == L"1";
        if (ImGui::Checkbox("Look up each game's graphics APIs on PCGamingWiki", &pw)) SaveSetting(L"PCGamingWiki", pw ? L"1" : L"0");
        Tooltip("Reads each game's page on pcgamingwiki.com for the APIs it supports (found by name; Steam games are checked "
                "against their app id). More reliable than reading the executable, for example for games that load Vulkan or "
                "Direct3D 12 at run time. Results are cached for a month; the first scan of a large library takes a few minutes.");
        bool ask = LoadSetting(L"NvAskOnInstall", L"1") == L"1";
        if (ImGui::Checkbox("Ask about NVIDIA settings and shaders when installing", &ask)) SaveSetting(L"NvAskOnInstall", ask ? L"1" : L"0");
        Tooltip("Before each install, asks whether to set the game's NVIDIA profile to G-SYNC off and Vertical Sync on. "
                "Off: the last choices are used without asking.");
    }
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextUnformatted("Other folders");
    ImGui::PushStyleColor(ImGuiCol_Text, kGrey);
    ImGui::TextWrapped("Each sub-folder is taken as one game (or the folder itself, if it has the game's .exe).");
    ImGui::PopStyleColor();
    int del = -1;
    for (int i = 0; i < (int)o.folders.size(); i++)
    {
        ImGui::PushID(i);
        if (ImGui::SmallButton("Remove")) del = i;
        ImGui::SameLine();
        ImGui::TextUnformatted(U8(o.folders[i]).c_str());
        ImGui::PopID();
    }
    if (o.folders.empty()) ImGui::TextColored(kGrey, "(none)");
    if (del >= 0) o.folders.erase(o.folders.begin() + del);
    if (ImGui::Button("Add folder..."))
    {
        std::wstring d = PickFolder(hwnd, L"Folder with games");
        if (!d.empty()) o.folders.push_back(d);
    }
    ImGui::Spacing();
    ImGui::Separator();
    bool any = o.steam || o.epic || o.gog || o.xbox || o.bnet || !o.folders.empty();
    ImGui::BeginDisabled(!any || g_app.busy);
    if (ImGui::Button("Scan"))
    {
        SaveScanOptions(o);
        ImGui::CloseCurrentPopup();
        StartScan(true);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) { g_app.opt = LoadScanOptions(); ImGui::CloseCurrentPopup(); }
    if (!open) g_app.opt = LoadScanOptions();     // closed with the X
    ImGui::EndPopup();
}

static void DrawFrame(HWND hwnd)
{
    ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    // (no NoSavedSettings: the game table's column widths, order and sort are kept in manager_ui.ini)
    ImGui::Begin("main", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus);
    DrawTop(hwnd);
    // Table | splitter | detail pane. Drag the splitter to give either side more room; the share is remembered.
    static float split = -1.0f;
    if (split < 0.0f) { split = (float)_wtof(LoadSetting(L"Split", L"0.6").c_str()); if (split < 0.2f || split > 0.9f) split = 0.6f; }
    float avail = ImGui::GetContentRegionAvail().x;
    const float sw = std::max(6.0f, ImGui::GetFontSize() * 0.4f);
    float tableW = std::clamp(avail * split, ImGui::GetFontSize() * 12, avail - sw - ImGui::GetFontSize() * 16);
    ImGui::BeginChild("left", ImVec2(tableW, 0));
    DrawTable(ImGui::GetContentRegionAvail().y);
    ImGui::EndChild();
    ImGui::SameLine(0, 0);
    ImGui::InvisibleButton("##split", ImVec2(sw, ImGui::GetContentRegionAvail().y));
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (ImGui::IsItemActive())
    {
        split = std::clamp((tableW + ImGui::GetIO().MouseDelta.x) / std::max(avail, 1.0f), 0.2f, 0.9f);
        ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2((a.x + b.x) * 0.5f - 1, a.y), ImVec2((a.x + b.x) * 0.5f + 1, b.y),
                                                  ImGui::GetColorU32(ImGuiCol_SeparatorActive));
    }
    if (ImGui::IsItemDeactivated()) SaveSetting(L"Split", std::to_wstring(split));
    ImGui::SameLine(0, 0);
    ImGui::BeginChild("detail", ImVec2(0, 0), ImGuiChildFlags_Borders);
    DrawDetail(hwnd);
    ImGui::EndChild();
    DrawLibraries(hwnd);
    DrawInstallQuestion();
    DrawRiskQuestion();
    DrawNotes();
    if (g_runAfter) { auto f = std::move(g_runAfter); g_runAfter = nullptr; f(); }
    DrawJob();
    ImGui::End();
}

static void SetupStyle(float scale)
{
    ImGuiStyle &st = ImGui::GetStyle();
    st = ImGuiStyle();
    ImGui::StyleColorsDark();
    st.WindowRounding = 0; st.FrameRounding = 4; st.GrabRounding = 4; st.ChildRounding = 4; st.PopupRounding = 4;
    st.FramePadding = ImVec2(8, 4); st.ItemSpacing = ImVec2(8, 6); st.WindowPadding = ImVec2(12, 10);
    ImVec4 *c = st.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.09f, 0.09f, 0.10f, 1);
    c[ImGuiCol_ChildBg] = ImVec4(0.11f, 0.11f, 0.12f, 1);
    c[ImGuiCol_PopupBg] = ImVec4(0.12f, 0.12f, 0.13f, 1);
    c[ImGuiCol_FrameBg] = ImVec4(0.17f, 0.17f, 0.19f, 1);
    c[ImGuiCol_Button] = ImVec4(0.20f, 0.36f, 0.58f, 1);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.26f, 0.45f, 0.72f, 1);
    c[ImGuiCol_ButtonActive] = ImVec4(0.18f, 0.32f, 0.52f, 1);
    c[ImGuiCol_Header] = ImVec4(0.20f, 0.36f, 0.58f, 0.55f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.26f, 0.45f, 0.72f, 0.45f);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1, 1, 1, 0.025f);
    st.ScaleAllSizes(scale);
}

// Latin with accents, Greek, Cyrillic, punctuation and symbols such as ™ and ® that game names use
static const ImWchar kRanges[] = { 0x0020, 0x024F, 0x0370, 0x03FF, 0x0400, 0x052F, 0x2000, 0x206F, 0x20A0, 0x20CF,
                                   0x2100, 0x214F, 0x2190, 0x21FF, 0x2460, 0x24FF, 0 };

static void LoadFonts(float scale)
{
    ImGuiIO &io = ImGui::GetIO();
    io.Fonts->Clear();
    wchar_t win[MAX_PATH];
    GetWindowsDirectoryW(win, MAX_PATH);
    std::string font = U8(std::wstring(win) + L"\\Fonts\\segoeui.ttf");
    ImFontConfig cfg;
    cfg.OversampleH = 2;
    if (GetFileAttributesA(font.c_str()) == INVALID_FILE_ATTRIBUTES ||
        !io.Fonts->AddFontFromFileTTF(font.c_str(), 17.0f * scale, &cfg, kRanges))
    {
        ImFontConfig d;
        d.SizePixels = 13.0f * scale;
        io.Fonts->AddFontDefault(&d);
    }
}

// Runs the Manager elevated to grant the user's account "Increase scheduling priority"; "" or the error.
static std::string GrantPriorityElevated(const std::wstring &sid, bool remove)
{
    if (IsElevated()) return GrantRealtimeGpuPriority(sid, remove);
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring args = (remove ? L"--remove-priority " : L"--grant-priority ") + sid;
    SHELLEXECUTEINFOW ei = { sizeof(ei) };
    ei.fMask = SEE_MASK_NOCLOSEPROCESS;
    ei.lpVerb = L"runas";
    ei.lpFile = self;
    ei.lpParameters = args.c_str();
    ei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&ei) || !ei.hProcess)
        return GetLastError() == ERROR_CANCELLED ? "Administrator rights weren't granted." : "Couldn't start the Manager as administrator.";
    WaitForSingleObject(ei.hProcess, 30000);
    DWORD code = 1;
    GetExitCodeProcess(ei.hProcess, &code);
    CloseHandle(ei.hProcess);
    return code == 0 ? "" : remove ? "Windows refused to remove the right." : "Windows refused to add the right.";
}

// Runs the Manager elevated for the all-users Vulkan layer registration (HKLM); "" or the error.
static std::string VkMachineElevated(bool add, const std::wstring &dir)
{
    if (IsElevated()) return RegisterVulkanLayerMachine(add, dir);
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring args = std::wstring(L"--vk-machine ") + (add ? L"add" : L"remove") + L" \"" + dir + L"\"";
    SHELLEXECUTEINFOW ei = { sizeof(ei) };
    ei.fMask = SEE_MASK_NOCLOSEPROCESS;
    ei.lpVerb = L"runas";
    ei.lpFile = self;
    ei.lpParameters = args.c_str();
    ei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&ei) || !ei.hProcess)
        return GetLastError() == ERROR_CANCELLED ? "Administrator rights weren't granted." : "Couldn't start the Manager as administrator.";
    WaitForSingleObject(ei.hProcess, 30000);
    DWORD code = 1;
    GetExitCodeProcess(ei.hProcess, &code);
    CloseHandle(ei.hProcess);
    return code == 0 ? "" : "The all-users registration failed.";
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int)
{
    {
        // Elevated helper: BFIPresenterManager.exe --vk-machine add|remove "<layer folder>"
        int argc = 0;
        wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        // Elevated helper: BFIPresenterManager.exe --grant-priority <user SID>
        if (argv && argc >= 3 && (wcscmp(argv[1], L"--grant-priority") == 0 || wcscmp(argv[1], L"--remove-priority") == 0))
        {
            const std::string e = GrantRealtimeGpuPriority(argv[2], wcscmp(argv[1], L"--remove-priority") == 0);
            LocalFree(argv);
            return e.empty() ? 0 : 1;
        }
        if (argv && argc >= 4 && wcscmp(argv[1], L"--vk-machine") == 0)
        {
            const std::string e = RegisterVulkanLayerMachine(wcscmp(argv[2], L"add") == 0, argv[3]);
            LocalFree(argv);
            return e.empty() ? 0 : 1;
        }
        if (argv) LocalFree(argv);
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ImGui_ImplWin32_EnableDpiAwareness();
    WNDCLASSEXW wc = { sizeof(wc), CS_CLASSDC, WndProc, 0, 0, inst, LoadIconW(inst, MAKEINTRESOURCEW(1)), LoadCursor(nullptr, IDC_ARROW),
                       nullptr, nullptr, L"BFIPresenterManager", nullptr };
    RegisterClassExW(&wc);
    // Where the window was last time, if that is still on a monitor; else centred on the monitor with the mouse.
    RECT saved{};
    bool maximized = false, haveSaved = false;
    {
        std::wstring ws = LoadSetting(L"Window", L"");
        int a, b, c, d, m;
        if (swscanf(ws.c_str(), L"%d,%d,%d,%d,%d", &a, &b, &c, &d, &m) == 5 && c - a > 200 && d - b > 150)
        {
            saved = { a, b, c, d };
            maximized = m != 0;
            haveSaved = MonitorFromRect(&saved, MONITOR_DEFAULTTONULL) != nullptr;
        }
    }
    POINT pt{};
    GetCursorPos(&pt);
    HMONITOR mon = haveSaved ? MonitorFromRect(&saved, MONITOR_DEFAULTTONEAREST) : MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    g_dpiScale = ImGui_ImplWin32_GetDpiScaleForMonitor(mon);
    if (g_dpiScale < 1.0f) g_dpiScale = 1.0f;
    const RECT &wa = mi.rcWork;
    int waW = wa.right - wa.left, waH = wa.bottom - wa.top;
    int w, h, x, y;
    if (haveSaved) { w = saved.right - saved.left; h = saved.bottom - saved.top; x = saved.left; y = saved.top; }
    else { w = (int)(1280 * g_dpiScale); h = (int)(820 * g_dpiScale); x = 0; y = 0; }
    // never larger than the work area, and never with the title bar off screen
    w = std::min(w, waW * 95 / 100);
    h = std::min(h, waH * 92 / 100);
    if (!haveSaved) { x = wa.left + (waW - w) / 2; y = wa.top + (waH - h) / 2; }
    x = std::max((int)wa.left, std::min(x, (int)wa.right - w));
    y = std::max((int)wa.top, std::min(y, (int)wa.bottom - h));
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"BFI Presenter Manager " MANAGER_VERSION, WS_OVERLAPPEDWINDOW, x, y, w, h,
                              nullptr, nullptr, inst, nullptr);
    if (!CreateDevice(hwnd))
    {
        CleanupDevice();
        MessageBoxW(nullptr, L"Couldn't create a Direct3D 11 device.", L"BFI Presenter Manager", MB_ICONERROR);
        return 1;
    }
    ShowWindow(hwnd, maximized ? SW_SHOWMAXIMIZED : SW_SHOWDEFAULT);
    UpdateWindow(hwnd);

    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    // ImGui's own settings file: only the game table's columns (widths, order, hidden, sort) are worth keeping
    static std::string uiIni = U8(DataDir() + L"\\manager_ui.ini");
    io.IniFilename = uiIni.c_str();
    io.ConfigDebugHighlightIdConflicts = false;     // never show ImGui's programmer popup to users
    SetupStyle(g_dpiScale);
    LoadFonts(g_dpiScale);
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_dev, g_ctx);

    // initial state
    CleanupOldManagerExe();
    g_app.opt = LoadScanOptions();
    std::wstring srcDir = LoadSetting(L"Source", L"");
    if (!srcDir.empty()) g_app.src = SourceFromFolder(srcDir);
    if (!g_app.src.ok()) g_app.src = CachedRelease();
    g_app.vk = DetectVulkanLayer();
    g_app.nvOk = NvAvailable();
    if (LoadGameList(g_app.games)) StartScan(false);      // the saved list, re-checked in the background
    else g_app.showLibraries = true;                      // first start: choose libraries, then scan

    bool done = false;
    while (!done)
    {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&m);
            DispatchMessageW(&m);
            if (m.message == WM_QUIT) done = true;
        }
        if (done) break;
        if (IsIconic(hwnd)) { Sleep(50); continue; }
        if (g_resizeW)
        {
            CleanupRT();
            g_sc->ResizeBuffers(0, g_resizeW, g_resizeH, DXGI_FORMAT_UNKNOWN, 0);
            g_resizeW = g_resizeH = 0;
            CreateRT();
        }
        if (g_dpiChanged)
        {
            g_dpiChanged = false;
            SetupStyle(g_dpiScale);
            LoadFonts(g_dpiScale);
            ImGui_ImplDX11_InvalidateDeviceObjects();
        }
        PollWorker();
        if (g_app.restart && !g_job.active)
        {
            wchar_t self[MAX_PATH * 2]{};
            GetModuleFileNameW(nullptr, self, MAX_PATH * 2);
            ShellExecuteW(nullptr, L"open", self, nullptr, nullptr, SW_SHOWNORMAL);
            break;
        }
        StepJob();
        // A drive was connected: rescan once it has settled, if a list was made before and nothing else runs.
        if (g_driveArrived && GetTickCount64() - g_driveArrived > 3000 && !g_app.busy && g_app.scannedOnce && !g_job.active)
        {
            g_driveArrived = 0;
            StartScan(true);
        }
        // Using a downloaded release (not a folder picked by hand): look for a newer one once per session.
        if (g_app.scannedOnce && !g_app.checkedOnce && !g_app.busy)
        {
            g_app.checkedOnce = true;
            if (LoadSetting(L"AutoCheck", L"1") == L"1") StartFetch(LoadSetting(L"Source", L"").empty());   // also offers a new Manager
        }
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        DrawFrame(hwnd);
        ImGui::Render();
        const float clear[4] = { 0.09f, 0.09f, 0.10f, 1 };
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
        g_ctx->ClearRenderTargetView(g_rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_sc->Present(1, 0);
        if (!g_app.busy && !g_job.active && !ImGui::IsAnyItemActive()) MsgWaitForMultipleObjects(0, nullptr, FALSE, 100, QS_ALLINPUT);
    }
    JoinWorker();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDevice();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, inst);
    CoUninitialize();
    return 0;
}
