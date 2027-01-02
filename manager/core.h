// BFI Presenter Manager -- game discovery, detection and install actions (no UI).
// Copyright (C) 2026 artzox. SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <string>
#include <vector>
#include <functional>

#define MANAGER_VERSION "1.3.28-t1"
#define MANAGER_VERSION_W L"1.3.28-t1"

namespace bfi {

// UTF-8 <-> UTF-16
std::string  U8(const std::wstring &w);
std::wstring W(const std::string &s);
std::wstring Lower(std::wstring s);

enum Api : unsigned { ApiD3D9 = 1, ApiD3D10 = 2, ApiD3D11 = 4, ApiD3D12 = 8, ApiGL = 16, ApiVulkan = 32, ApiD3D8 = 64 };
std::string ApiText(unsigned apis);

// What BFI Presenter files a game needs.
enum class Route { Unknown, Addon64, Addon32, Vulkan, Shader, Unsupported };
inline bool IsAddonRoute(Route r) { return r == Route::Addon64 || r == Route::Addon32; }
inline bool UsesReShadeRoute(Route r) { return IsAddonRoute(r) || r == Route::Shader; }   // needs ReShade next to the game
extern const wchar_t *const kShaderFile;           // BFIPresenter_Shader.fx

const char *RouteText(Route r);

struct DllInfo {
    std::wstring path;
    std::string  product, description, version;
};

// One BFI Presenter release on disk (downloaded or a local folder).
struct Source {
    std::wstring dxDir;          // folder with BFIPresenter.addon64 / .addon32 / example ini
    std::wstring vkDir;          // folder with BFIPresenterVK.dll / json / ready ini
    std::string  dxVersion, vkVersion;
    std::string  label;          // "GitHub v1.0.2" or the folder
    std::string  vkMissing;      // Vulkan layer files missing from the folder (then vkDir is empty)
    std::wstring shaderFile;     // BFIPresenter_Shader.fx (the shader version), if the release has it
    std::string  shaderVersion;
    bool ok() const { return !dxDir.empty() || !vkDir.empty(); }
};

// The shaders from https://github.com/artzox the Manager can add to a game's ReShade: one .fx file each.
struct Effect { const char *name; const wchar_t *file; const char *repo; const char *technique; const char *what; };
constexpr int kEffects = 2;
extern const Effect kEffect[kEffects];           // 0 CRT-Standalone, 1 Film-Standalone
struct EffectState { std::wstring path; std::string version; };   // the copy ReShade finds in the game; version "?" = can't be told

struct Game {
    std::string  name, store;    // store: Steam, Epic, GOG, Xbox, Battle.net, Folder
    std::string  appid;          // Steam app id, if any
    bool         vrOnly = false; // found while scanning: plays only in a VR headset
    bool         online = false; // Steam lists it as multiplayer / online (PvP, co-op, MMO)
    std::string  antiCheat;      // anti-cheat found in the game's folder ("Easy Anti-Cheat", "BattlEye", ...)
    std::wstring root;           // install folder
    std::vector<std::wstring> exes;   // candidates, best first
    std::wstring exe;            // chosen (best or the user's override)
    bool         exeOverride = false;
    int          bits = 0;       // 32, 64, 0 unknown
    unsigned     apis = 0;       // what the route is decided on: PCGamingWiki if known, else the executable
    unsigned     exeApis = 0;    // read from the executable and the DLLs next to it
    bool         pcgwKnown = false;
    unsigned     pcgwApis = 0;   // from PCGamingWiki
    std::string  pcgwText;       // e.g. "Direct3D 12, 11; Vulkan"
    int          pcgwHdr = 0;    // PCGamingWiki's HDR row: one of the PcgwHdr values below
    std::string  hdrMods;        // HDR mods listed for the game (RenoDX, Luma), e.g. "RenoDX; Luma (in progress)"
    bool         hdrModWorking = false;   // at least one of them is listed as working
    // Detected next to the exe
    bool         reshade = false;
    DllInfo      reshadeDll;     // the ReShade DLL (any name: dxgi.dll, ReShade64.dll, ...)
    bool         optiscaler = false, dxvk = false, dgvoodoo = false, specialK = false;
    // RE Engine (re_chunk_000.pak next to the exe): ReShade there usually needs REFramework (its dinput8.dll), or the game
    // crashes at start or ReShade never shows -- which looks like BFI Presenter not working.
    bool         reEngine = false;
    bool         reframework = false;     // REFramework's dinput8.dll next to the exe
    std::string  reframeworkVersion;      // the nightly the Manager installed (e.g. "nightly-01394"), if it did
    std::string  dinput8Other;            // dinput8.dll next to the exe that isn't REFramework (e.g. "OptiScaler")
    std::wstring addonPath;      // installed BFIPresenter.addon64/32, if any
    std::string  addonVersion;
    bool         addonWrongBits = false;
    std::wstring shaderPath;     // installed BFIPresenter_Shader.fx, if any
    std::string  shaderVersion;
    bool         shaderOn = false;          // enabled in the active ReShade preset
    EffectState  fx[kEffects];
    std::wstring shaderDir, presetPath;     // where ReShade looks for effects / its active preset
    bool         shaderRecommended = false; // the tested-games list recommends the shader for this game
    bool         selfResizeRecommended = false;  // the tested-games list: BFI needs PresenterResize to start in this game
    int          selfResizeValue = 1;            // ... and which value: 2 where the game also recreates its swap chain (PresenterResize=2)
    int          selfResize = -1;           // PresenterResize in the game's BFIPresenter.ini (-1: not set, the add-on's default 0)
    bool         reshadeVkIni = false;      // ReShade.ini next to the exe: ReShade's Vulkan layer is on for this game
    bool         ini = false;    // BFIPresenter.ini next to the add-on or the exe
    std::wstring remixDir;       // RTX Remix: the folder of NvRemixBridge.exe, the program that renders through Vulkan
    std::wstring iniPath;
    Route        route = Route::Unknown;
    std::vector<std::string> notes;   // shown in the detail pane
    std::string  tested;         // matching line from the tested-games list
    // NVIDIA profile (filled by the app from nvdrs)
    bool         nvKnown = false;
    std::wstring nvProfile;
    long long    nvVrr = -1, nvVsync = -1;
    bool         nvVrrOwn = false, nvVsyncOwn = false;
    long long    nvGl = -1;      // Vulkan/OpenGL present method
    bool         nvGlOwn = false;
    long long    nvPower = -1;   // Power management mode
    bool         nvPowerOwn = false;
    bool         hidden = false;
};

struct VulkanLayerState {
    bool installed = false;      // registered (for this user or all users) and the files exist
    bool user = false;           // registered for this Windows user (HKCU)
    bool machine = false;        // registered for all users (HKLM): also loads in games run as administrator
    std::string version;
    std::wstring dir;
    bool reshadeLayer = false;   // ReShade's own Vulkan layer is registered
    bool reshadeAfter = false;   // ReShade is listed after BFI Presenter (wrong order: its effects run on every refresh)
    std::string reshadeVersion;
    std::string elevatedWhy;     // why games here likely run as administrator ("" = no sign of it)
};

// ----- Settings (%LOCALAPPDATA%\BFIPresenter\manager.ini)
std::wstring DataDir();                       // %LOCALAPPDATA%\BFIPresenter
std::vector<std::wstring> LoadFolders();
void SaveFolders(const std::vector<std::wstring> &f);
std::wstring LoadSetting(const wchar_t *key, const wchar_t *def = L"");
void SaveSetting(const wchar_t *key, const std::wstring &v);
std::wstring RouteKey(const std::wstring &root);   // setting key for the per-game route choice
std::wstring LoadExeOverride(const std::wstring &root);
void SaveExeOverride(const std::wstring &root, const std::wstring &exe);

// ----- Discovery and detection
struct ScanOptions {
    bool steam = true, epic = true, gog = true, xbox = true, bnet = true;
    bool skipVr = true;          // leave out VR-only games (BFI needs a monitor or TV)
    std::vector<std::wstring> folders;
};
ScanOptions LoadScanOptions();
void SaveScanOptions(const ScanOptions &o);
struct LibraryInfo {
    bool steam = false, epic = false, gog = false, xbox = false, bnet = false;
    std::string steamText, epicText, gogText, xboxText, bnetText;
    std::vector<std::string> steamLibs;          // every Steam library folder (the first is Steam's own)
};
// Online or anti-cheat: ReShade with add-ons in such a game can count as cheating (a ban is possible).
inline bool OnlineRisk(const Game &g) { return g.online || !g.antiCheat.empty(); }
LibraryInfo FindLibraries();                    // which stores are installed (quick)
std::vector<Game> FindGames(const ScanOptions &opt,
                            const std::function<void(const std::string &)> &progress = nullptr,
                            int *vrSkipped = nullptr);    // how many VR-only games were left out
// The game list is kept between runs: saved after each scan, loaded (and re-detected) at start.
void SaveGameList(const std::vector<Game> &games);
bool LoadGameList(std::vector<Game> &games);    // false if there is no saved list
void DetectAll(std::vector<Game> &games, const std::function<void(const std::string &)> &progress = nullptr);
// PCGamingWiki's HDR row (the {{Video}} box's "hdr" field).
enum PcgwHdr { HdrUnknown = 0, HdrNative = 1, HdrNone = 2, HdrLimited = 3, HdrMod = 4, HdrNa = 5 };
const char *HdrText(int hdr);     // "native", "no", "limited", "mod", "n/a", "?"

// HDR mods: the RenoDX mods list (its wiki) and Luma's (its wiki, checked against the latest release's downloads).
// Blocking; cached for a day. Returns an error text, or empty.
std::string FetchHdrMods(const std::function<void(const std::string &)> &progress = nullptr);

// PCGamingWiki: graphics APIs per game (Steam by app id, others by page name). Blocking; caches results.
std::string FetchPcgw(std::vector<Game> &games, const std::function<void(const std::string &)> &progress = nullptr);
void Detect(Game &g);                          // (re)detects everything for g.exe
VulkanLayerState DetectVulkanLayer();
DllInfo ReadDllInfo(const std::wstring &path);
std::string BfiVersionOf(const std::wstring &file, bool vulkan);
std::string ShaderVersionOf(const std::wstring &file);

// ----- Sources
Source SourceFromFolder(const std::wstring &dir);    // searches dir (2 levels) for the release files
int CompareVersions(const std::string &a, const std::string &b);   // <0, 0, >0 ("" is lowest)

// ----- Actions. Each returns "" on success or an error message; every replaced file is backed up and logged.
std::string InstallOrUpdate(Game &g, const Source &src);
// PresenterResize ("Resize the game's swap chain to start BFI") in the game's BFIPresenter.ini, next to the add-on.
std::string SetPresenterResize(Game &g, bool on);
std::string Remove(Game &g, bool alsoIni);
std::string Revert(Game &g);                  // puts back the files the last action on this game replaced
bool CanRevert(const Game &g);
std::string InstallVulkanLayer(const Source &src);
std::string UninstallVulkanLayer();
// All-users registration (HKLM). Needs administrator rights: the Manager runs itself elevated
// with --vk-machine add|remove <dir> for it.
std::string RegisterVulkanLayerMachine(bool add, const std::wstring &dir);
bool IsElevated();
struct PrioState { bool held = false; unsigned long long logon = 0; std::wstring sid; };
PrioState RealtimeGpuPriorityState();                       // this process's token (as the games get it)
std::string GrantRealtimeGpuPriority(const std::wstring &sid, bool remove = false);   // elevated only
bool ExeRunsAsAdmin(const std::wstring &exe);    // "Run this program as an administrator" set for it
std::wstring BackupDir();
// Backups kept per game (0 = all), what there is, and deleting it: those beyond the number kept, or all of them.
int BackupsToKeep();
extern std::atomic<unsigned> g_backupGen;
struct BackupTotals { int count = 0, oldCount = 0; unsigned long long bytes = 0, oldBytes = 0; };
BackupTotals CountBackups(int keep);
unsigned long long DeleteOldBackups(int keep);
unsigned long long DeleteAllBackups();
std::wstring LogPath();

// ----- GitHub releases
struct RemoteRelease { std::string tag, dxUrl, vkUrl, notesUrl, mgrUrl, mgrVersion, toolsUrl, toolsVersion; bool ok = false; std::string error; };
RemoteRelease FetchLatestRelease();
// What's new: changelog entries for one part (tag "DX", "Vulkan", "Shader" or "Manager") newer than `from` and up
// to `to` ("" = no upper limit), newest first, from a release's CHANGELOG.md. title: the entry's bold first line.
struct ChangeItem { std::string version, title, text; };
std::vector<ChangeItem> WhatsNew(const std::wstring &changelog, const char *tag, const std::string &from, const std::string &to);
RemoteRelease ParseRelease(const std::string &json);           // blocking (call from a worker thread)
std::string DownloadRelease(const RemoteRelease &r, Source &out,
                            const std::function<void(const std::string &)> &progress);
Source CachedRelease();                        // newest release already downloaded, if any
// Downloads the Manager zip of r and puts its exe in place of the running one (which is renamed to .old).
// "" = done: start the new exe and quit.
std::string UpdateManagerExe(const RemoteRelease &r, const std::function<void(const std::string &)> &progress);
// ----- Tools (motion test, test game, log analyzer), kept in %LOCALAPPDATA%\BFIPresenter\tools.
// The motion test sits in a folder of its own (BFIMotionTest), which the game list shows as "BFI Motion Test" so
// ReShade and BFI Presenter install there like in a game; updates replace only the exe. The test game (BFITestGame) likewise,
// with its stand-in for DLSS (nvngx.dll).
std::wstring ToolsDir();
std::wstring MotionTestDir();
std::wstring MotionTestExe();
std::wstring TestGameDir();
std::wstring TestGameExe();
std::wstring LogAnalyzerHtml();
std::string CachedToolsVersion();               // "" = not downloaded
// Downloads the tools zip when it is newer than the copy here (r's, or the newest release that has one; r may be
// empty), or when a newer BFIPresenter-Tools zip lies next to the Manager. Blocking. "" = the tools are here and current (or GitHub couldn't be asked and a copy is here).
std::string EnsureTools(const RemoteRelease &r, const std::function<void(const std::string &)> &progress, std::string *note);
// The settings guide PDF (BFIPresenter-Settings-Guide.pdf) of the newest release that has one, downloaded when that
// release is newer than the copy here. Blocking. "" = *pdf is the file to open (the copy here if GitHub can't be asked).
std::string EnsureGuide(const std::function<void(const std::string &)> &progress, std::wstring *pdf, std::string *note);
Game ToolGame(bool testGame);                    // the motion test or the test game, detected; root empty if it isn't downloaded
void CleanupOldManagerExe();                   // removes the .old exe left by an update

// ----- ReShade (the add-on build from reshade.me)
std::string FetchReShadeVersions(std::vector<std::string> &out);     // newest first, from GitHub tags
std::vector<std::string> CachedReShadeVersions();                    // already downloaded
std::string EnsureReShade(const std::string &version, const std::function<void(const std::string &)> &progress);
// Installs (no ReShade yet) or changes the version of (ReShade present) ReShade for the game. "" = done;
// *note gets a hint that isn't an error (OptiScaler).
std::string InstallReShade(Game &g, const std::string &version, std::string *note = nullptr);
// Vulkan games: turns ReShade's own (system-wide) Vulkan layer on or off for the game, the way ReShade's setup
// does: ReShade.ini next to the exe (what the layer looks for) and the exe in ReShadeApps.ini (the setup's list).
std::string SetReShadeVulkan(Game &g, bool on, std::string *note = nullptr);

// ----- CRT-Standalone and Film-Standalone. mask: bit i = kEffect[i].
// Asks GitHub for the newest release of each and downloads what isn't here yet, and ReShade.fxh (crosire's, which both
// include). Blocking. "" = a copy of everything asked for is here (GitHub out of reach: the copy from before is used).
std::string EnsureEffects(int mask, const std::function<void(const std::string &)> &progress);
void CheckEffectVersions();                      // only looks which release is the newest. Blocking
std::string LatestEffect(int i);                 // the newest version seen ("" = not known)
bool EffectOutdated(const Game &g, int i);       // installed, and older than that
bool EffectsPossible(const Game &g);             // ReShade is there to load them
// Copies them where the game's ReShade looks for effects, with ReShade.fxh where it has none. A copy that is already there is
// replaced where it is; a newer one is left alone. Not switched on: that is done in ReShade's own list.
std::string InstallEffects(Game &g, int mask);
std::string RemoveEffect(Game &g, int i);

// ----- REFramework (RE Engine games), the latest nightly build from praydog/REFramework-nightly (REFramework.zip, which
// works in every supported RE Engine game; only its dinput8.dll is used, as its notes say for play without VR).
// Blocking: finds the latest nightly and downloads it once into %LOCALAPPDATA%\BFIPresenter\reframework\<tag>. *tag gets it.
std::string EnsureREFramework(std::string *tag, const std::function<void(const std::string &)> &progress);
// Puts that nightly's dinput8.dll next to the game's exe (an older REFramework there is replaced, backed up first).
std::string InstallREFramework(Game &g, const std::string &tag);

// Open a folder or file in Explorer.
void OpenInExplorer(const std::wstring &path, bool select);

} // namespace bfi
