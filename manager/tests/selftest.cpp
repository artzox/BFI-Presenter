// Self-test for the manager's core (detection and install actions) on a fake game library.
// Build: tests/build_selftest.sh; run: wine selftest.exe <fixture dir> <release dir>
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <cstdio>
#include "../core.h"

using namespace bfi;

static int g_fail = 0;
#define CHECK(c, ...) do { if (c) printf("  ok   " __VA_ARGS__); else { printf("  FAIL " __VA_ARGS__); g_fail++; } printf("\n"); } while (0)

static Game *Find(std::vector<Game> &gs, const char *name)
{
    for (auto &g : gs) if (g.name == name) return &g;
    return nullptr;
}

static void Dump(const Game &g)
{
    printf("%-28s %-6s bits=%-2d api=%-14s route=%-20s reshade=%s %s addon=%s ini=%d exe=%s\n", g.name.c_str(), g.store.c_str(),
           g.bits, ApiText(g.apis).c_str(), RouteText(g.route), g.reshade ? U8(g.reshadeDll.path.substr(g.reshadeDll.path.find_last_of(L'\\') + 1)).c_str() : "-",
           g.reshadeDll.version.c_str(), g.addonVersion.c_str(), g.ini, U8(g.exe.substr(g.root.size())).c_str());
    for (auto &n : g.notes) printf("      note: %s\n", n.c_str());
    if (!g.tested.empty()) printf("      tested: %s\n", g.tested.c_str());
}

int wmain(int argc, wchar_t **argv)
{
    if (argc < 3) { printf("usage: selftest <games dir> <release dir>\n"); return 2; }
    std::wstring games = argv[1], rel = argv[2];
    ScanOptions o;
    o.steam = o.epic = o.gog = o.xbox = o.bnet = false;
    o.folders = { games };
    int vrLeft = 0;
    auto all = FindGames(o, nullptr, &vrLeft);
    printf("found %zu games\n", all.size());
    CHECK(!Find(all, "Skyrim VR") && vrLeft == 1, "folder game with VR in its title left out (%d)", vrLeft);
    {
        ScanOptions s2;
        s2.epic = s2.gog = s2.xbox = false;
        int vr2 = 0;
        auto st = FindGames(s2, nullptr, &vr2);
        Game *fl = Find(st, "Flat Game"), *ho = Find(st, "Headset Only"), *sv = Find(st, "Sim VR"), *d4 = Find(st, "Diablo IV");
        CHECK(fl && fl->store == "Steam" && fl->appid == "10", "Steam: library from the registry and libraryfolders.vdf");
        CHECK(!ho && vr2 == 1, "Steam: onlyvrsupport in appinfo.vdf left out (%d)", vr2);
        CHECK(sv != nullptr, "Steam: \"VR\" in the title but not VR-only in appinfo.vdf kept");
        CHECK(fl && fl->online && sv && !sv->online, "Steam: Online PvP category in appinfo.vdf marks the game online, single-player not");
        CHECK(d4 && d4->store == "Battle.net" && !Find(st, "Battle.net"), "Battle.net: game from its uninstall entry, not the launcher");
        s2.skipVr = false;
        st = FindGames(s2);
        CHECK(Find(st, "Headset Only") != nullptr, "VR-only game listed with the option off");
    }
    for (auto &g : all) Dump(g);
    {
        Game *ar = Find(all, "ArenaGame"), *wf0 = Find(all, "Wreckfest");
        CHECK(ar && ar->antiCheat == "Easy Anti-Cheat" && OnlineRisk(*ar), "ArenaGame: Easy Anti-Cheat in its folder found");
        CHECK(wf0 && wf0->antiCheat.empty() && !OnlineRisk(*wf0), "Wreckfest (folder): no anti-cheat, no online warning");
    }
    {
        LibraryInfo li = FindLibraries();
        CHECK(li.steam && !li.steamLibs.empty(), "Steam libraries listed (%zu)", li.steamLibs.size());
    }

    Game *wf = Find(all, "Wreckfest"), *aw = Find(all, "Alan Wake"), *op = Find(all, "OptiGame"), *rd = Find(all, "Red Dead Redemption 2"),
         *h2 = Find(all, "Heretic II"), *nr = Find(all, "NoReShade"), *ue = Find(all, "UEGame");
    CHECK(wf && aw && op && rd && h2 && nr && ue, "all fixture games found");
    if (g_fail) return 1;
    CHECK(wf->bits == 64 && (wf->apis & ApiD3D11) && wf->route == Route::Addon64 && wf->reshade, "Wreckfest: 64-bit D3D11, DX add-on, ReShade");
    CHECK(wf->tested.find("DX11GamePresent") != std::string::npos, "Wreckfest: tested-games note");
    CHECK(aw->bits == 32 && (aw->apis & ApiD3D9) && aw->route == Route::Addon32, "Alan Wake: 32-bit D3D9 -> addon32");
    CHECK(op->reshade && op->optiscaler && op->reshadeDll.path.find(L"ReShade64.dll") != std::wstring::npos && op->reshadeDll.version == "6.4.1",
          "OptiGame: ReShade64.dll next to OptiScaler's dxgi.dll, version 6.4.1");
    CHECK(rd->route == Route::Vulkan && (rd->apis & ApiVulkan), "RDR2: Vulkan route");
    CHECK(h2->bits == 32 && (h2->apis & ApiGL) && h2->route == Route::Addon32 && h2->reshade, "Heretic II: 32-bit OpenGL, addon32");
    CHECK(!nr->reshade, "NoReShade: no ReShade");
    CHECK(ue->exe.find(L"Shipping") != std::wstring::npos && ue->reshade, "UEGame: picks the Shipping exe with ReShade");
    Game *de = Find(all, "DOOM Eternal"), *hd = Find(all, "Hades II"), *bp = Find(all, "Burnout Paradise Remastered"), *pf = Find(all, "PerfGame");
    CHECK(de && de->exe.find(L"DOOMEternalx64vk.exe") != std::wstring::npos, "DOOM Eternal: DOOMEternalx64vk.exe, not idTechLauncher");
    CHECK(hd && hd->exe.find(L"Ship\\Hades2.exe") != std::wstring::npos, "Hades II: Ship\\Hades2.exe, not F10.exe");
    CHECK(bp && bp->exe.find(L"BurnoutPR.exe") != std::wstring::npos, "Burnout: BurnoutPR.exe, not the trial");
    CHECK(pf && !(pf->apis & ApiD3D9) && (pf->apis & ApiVulkan) && (pf->apis & ApiD3D12), "D3DPERF-only d3d9 import ignored: %s", pf ? ApiText(pf->apis).c_str() : "-");

    Source src = SourceFromFolder(rel);
    printf("source dx=%s vk=%s\n", src.dxVersion.c_str(), src.vkVersion.c_str());
    CHECK(!src.dxDir.empty() && !src.vkDir.empty() && !src.dxVersion.empty(), "release folder recognised");
    CHECK(isdigit((unsigned char)src.dxVersion[0]) && src.dxVersion == src.vkVersion, "the release's versions read from its files (add-on %s, layer %s)", src.dxVersion.c_str(), src.vkVersion.c_str());

    // install, update, revert, remove
    std::string e = InstallOrUpdate(*wf, src);
    CHECK(e.empty() && wf->addonVersion == src.dxVersion, "Wreckfest install (%s)", e.c_str());
    e = InstallOrUpdate(*aw, src);
    CHECK(e.empty() && wf->addonPath.size() && aw->addonPath.find(L"addon32") != std::wstring::npos && !aw->addonWrongBits, "Alan Wake install addon32 (%s)", e.c_str());
    e = InstallOrUpdate(*nr, src);
    CHECK(!e.empty(), "NoReShade install refused: %s", e.c_str());

    // older add-on in OptiGame, then update and revert twice
    {
        std::wstring old = op->exe.substr(0, op->exe.find_last_of(L'\\')) + L"\\BFIPresenter.addon64";
        FILE *f = _wfopen(old.c_str(), L"wb");
        fputs("xx BFI Presenter v1.0.1 xx", f);
        fclose(f);
        Detect(*op);
        CHECK(op->addonVersion == "1.0.1", "OptiGame: old add-on 1.0.1 detected");
        e = InstallOrUpdate(*op, src);
        CHECK(e.empty() && op->addonVersion == src.dxVersion, "OptiGame updated to %s (%s)", op->addonVersion.c_str(), e.c_str());
        CHECK(CanRevert(*op), "OptiGame can revert");
        e = Revert(*op);
        CHECK(e.empty() && op->addonVersion == "1.0.1", "OptiGame reverted to %s (%s)", op->addonVersion.c_str(), e.c_str());
        CHECK(!CanRevert(*op), "OptiGame: nothing more to revert");
        e = Remove(*op, false);
        CHECK(e.empty() && op->addonPath.empty(), "OptiGame removed");
        e = Revert(*op);
        CHECK(e.empty() && op->addonVersion == "1.0.1", "OptiGame remove reverted (%s)", op->addonVersion.c_str());
    }
    // wrong bits: put addon64 into the 32-bit Heretic II, install replaces it
    {
        std::wstring d = h2->exe.substr(0, h2->exe.find_last_of(L'\\'));
        CopyFileW((src.dxDir + L"\\BFIPresenter.addon64").c_str(), (d + L"\\BFIPresenter.addon64").c_str(), FALSE);
        Detect(*h2);
        CHECK(h2->addonWrongBits, "Heretic II: wrong-bit add-on detected");
        e = InstallOrUpdate(*h2, src);
        CHECK(e.empty() && !h2->addonWrongBits && GetFileAttributesW((d + L"\\BFIPresenter.addon64").c_str()) == INVALID_FILE_ATTRIBUTES,
              "Heretic II: addon32 installed, addon64 removed (%s)", e.c_str());
    }
    // Vulkan route
    e = InstallOrUpdate(*rd, src);
    VulkanLayerState vs = DetectVulkanLayer();
    CHECK(e.empty() && rd->ini && vs.installed && vs.version == src.vkVersion, "RDR2: layer %s installed and ini copied (%s)", vs.version.c_str(), e.c_str());
    CHECK(vs.user && vs.machine == IsElevated(), "layer for this user%s", IsElevated() ? " and all users (elevated)" : "");
    if (IsElevated())
    {
        // ReShade's layer added after ours (a ReShade reinstall): wrong order, then fixed by registering again.
        HKEY k;
        const wchar_t *key = L"SOFTWARE\\Khronos\\Vulkan\\ImplicitLayers";
        std::wstring rsJson = rel + L"\\ReShade64_fake.json";
        { HANDLE f = CreateFileW(rsJson.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr); if (f != INVALID_HANDLE_VALUE) CloseHandle(f); }
        if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, key, 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) == ERROR_SUCCESS)
        {
            DWORD zero = 0;
            RegSetValueExW(k, rsJson.c_str(), 0, REG_DWORD, (const BYTE *)&zero, sizeof(zero));
            RegCloseKey(k);
        }
        VulkanLayerState w = DetectVulkanLayer();
        CHECK(w.reshadeLayer && w.reshadeAfter, "ReShade listed after BFI Presenter detected");
        RegisterVulkanLayerMachine(true, vs.dir);
        w = DetectVulkanLayer();
        // Wine lists registry values alphabetically, Windows in the order they were added.
        const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
        CHECK(w.machine && (wine || !w.reshadeAfter), "registered again: BFI Presenter after ReShade%s", wine ? " (order not checked under Wine)" : "");
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, KEY_WRITE, &k) == ERROR_SUCCESS) { RegDeleteValueW(k, rsJson.c_str()); RegCloseKey(k); }
    }
    e = Remove(*rd, false);
    CHECK(e.empty() && !rd->ini, "RDR2: ini removed");
    UninstallVulkanLayer();
    CHECK(!DetectVulkanLayer().installed, "layer unregistered");

    // ReShade from a setup exe (a zip appended to an exe), then installed and changed
    {
        std::wstring rsDir = DataDir() + L"\\reshade\\9.9.8";
        CreateDirectoryW((DataDir() + L"\\reshade").c_str(), nullptr);
        CreateDirectoryW(rsDir.c_str(), nullptr);
        CopyFileW((std::wstring(argv[1]) + L"\\..\\bin\\rssetup.exe").c_str(), (rsDir + L"\\ReShade_Setup_9.9.8_Addon.exe").c_str(), FALSE);
        DeleteFileW((rsDir + L"\\ReShade64.dll").c_str());
        DeleteFileW((rsDir + L"\\ReShade32.dll").c_str());
        e = EnsureReShade("9.9.8", nullptr);
        CHECK(e.empty() && ReadDllInfo(rsDir + L"\\ReShade64.dll").product == "ReShade", "ReShade unpacked from its setup (%s)", e.c_str());
        e = InstallReShade(*nr, "9.9.8");
        CHECK(e.empty() && nr->reshade && nr->reshadeDll.path.find(L"dxgi.dll") != std::wstring::npos, "NoReShade: ReShade installed as dxgi.dll (%s)", e.c_str());
        e = InstallReShade(*op, "9.9.8");
        CHECK(e.empty() && op->reshadeDll.path.find(L"ReShade64.dll") != std::wstring::npos, "OptiGame: ReShade64.dll replaced in place (%s)", e.c_str());
        CHECK(CanRevert(*op) && Revert(*op).empty() && op->reshadeDll.version == "6.4.1", "OptiGame: ReShade change undone (%s)", op->reshadeDll.version.c_str());
    }

    // BFI shader: add-on first, then the shader (removes the add-on, enables it last in the preset), back to the add-on
    {
        Game *sg = Find(all, "ShaderGame");
        CHECK(sg && sg->reshade, "ShaderGame found with ReShade");
        if (sg)
        {
            CHECK(!src.shaderFile.empty() && !src.shaderVersion.empty(), "release has the shader (v%s)", src.shaderVersion.c_str());
            std::wstring dir = sg->exe.substr(0, sg->exe.find_last_of(L'\\'));
            CHECK(sg->shaderDir == dir + L"\\fx\\Shaders" && sg->presetPath == dir + L"\\MyPreset.ini", "ReShade.ini paths read: %s",
                  U8(sg->shaderDir).c_str());
            e = InstallOrUpdate(*sg, src);
            CHECK(e.empty() && !sg->addonPath.empty(), "ShaderGame: add-on installed first (%s)", e.c_str());
            SaveSetting(RouteKey(sg->root).c_str(), L"shader");
            Detect(*sg);
            CHECK(sg->route == Route::Shader, "ShaderGame: route set to shader");
            e = InstallOrUpdate(*sg, src);
            std::string preset;
            { FILE *f = _wfopen(sg->presetPath.c_str(), L"rb"); char b[4096] = {}; if (f) { fread(b, 1, 4095, f); fclose(f); } preset = b; }
            CHECK(e.empty() && !sg->shaderPath.empty() && sg->shaderOn && sg->addonPath.empty(), "ShaderGame: shader installed and on, add-on removed (%s)", e.c_str());
            CHECK(preset.find("Techniques=CRT@CRT-Standalone.fx,BFIPresenter_Shader@BFIPresenter_Shader.fx\r\n") != std::string::npos &&
                  preset.find("TechniqueSorting=CRT@CRT-Standalone.fx,BFIPresenter_Shader@BFIPresenter_Shader.fx\r\n") != std::string::npos &&
                  preset.find("[CRT-Standalone.fx]") != std::string::npos, "ShaderGame: preset lists the shader last, rest kept");
            SaveSetting(RouteKey(sg->root).c_str(), L"dx");
            Detect(*sg);
            e = InstallOrUpdate(*sg, src);
            CHECK(e.empty() && sg->shaderPath.empty() && !sg->shaderOn && !sg->addonPath.empty(), "ShaderGame: back to the add-on, shader removed (%s)", e.c_str());
            e = Revert(*sg);
            CHECK(e.empty() && !sg->shaderPath.empty() && sg->shaderOn && sg->addonPath.empty(), "ShaderGame: undo puts the shader back (%s)", e.c_str());
            // a game without a preset: one is made
            SaveSetting(RouteKey(wf->root).c_str(), L"shader");
            Detect(*wf);
            e = InstallOrUpdate(*wf, src);
            CHECK(e.empty() && wf->shaderOn && wf->addonPath.empty(), "Wreckfest: shader with a new ReShadePreset.ini (%s)", e.c_str());
        }
    }

    {
        Game *ou = Find(all, "OldUnity");
        CHECK(ou && (ou->apis & ApiD3D11) && !(ou->apis & ApiGL), "OldUnity: engine in the exe with _Data\\Managed -> D3D11 (%s)", ou ? ApiText(ou->apis).c_str() : "-");
        Game *qr = Find(all, "QuakeRef"), *hl = Find(all, "HlGame");
        Game *wg = Find(all, "Witcher GOG");
        CHECK(wg && (wg->apis & ApiD3D12) && !(wg->apis & ApiGL), "Witcher GOG: OpenGL-only exe in bin\\x64_dx12 -> D3D12 (%s)", wg ? ApiText(wg->apis).c_str() : "-");
        Game *gd = Find(all, "GlDllGame");
        CHECK(gd && (gd->apis & ApiD3D12) && !(gd->apis & ApiGL), "GlDllGame: a DLL imports opengl32, the exe loads d3d12 -> D3D12 (%s)", gd ? ApiText(gd->apis).c_str() : "-");
        Game *w3 = Find(all, "The Witcher 3");
        CHECK(w3 && (w3->apis & ApiD3D11) && !(w3->apis & ApiGL), "Witcher 3: imports opengl32, loads d3d11 -> D3D11 (%s)", w3 ? ApiText(w3->apis).c_str() : "-");
        CHECK(qr && (qr->apis & ApiGL), "QuakeRef: LoadLibrary(\"opengl32\") in ref_gl.dll -> OpenGL (%s)", qr ? ApiText(qr->apis).c_str() : "-");
        CHECK(hl && (hl->apis & ApiD3D11), "HlGame: directx.hdll imports d3d11 -> D3D11 (%s)", hl ? ApiText(hl->apis).c_str() : "-");
        Game *sv = Find(all, "SdlVk");
        bool warned = false;
        if (sv) for (auto &n : sv->notes) if (n.find("Vulkan game with ReShade") != std::string::npos) warned = true;
        CHECK(sv && sv->route == Route::Vulkan && warned, "SdlVk: SDL3.dll ignored, Vulkan-only exe -> Vulkan layer, warns about dxgi.dll ReShade (%s)",
              sv ? ApiText(sv->apis).c_str() : "-");
        {
            std::string note;
            std::string e1 = SetReShadeVulkan(*rd, true, &note);
            bool on = rd->reshadeVkIni;
            std::string e2 = SetReShadeVulkan(*rd, false, &note);
            CHECK(e1.empty() && on && e2.empty() && !rd->reshadeVkIni, "RDR2: ReShade Vulkan on (ReShade.ini written) and off (%s%s)", e1.c_str(), e2.c_str());
        }
        Source none = SourceFromFolder(games);
        CHECK(!none.shaderFile.empty() && none.shaderVersion == src.shaderVersion, "a release without the shader gets the built-in one (v%s)", none.shaderVersion.c_str());
    }
    // a launcher that starts the real game
    {
        Game *il = Find(all, "Island Remastered"), *dr = Find(all, "DllRenderer"), *ul = Find(all, "UsedLauncher");
        CHECK(il && il->exe.find(L"bin\\scummvm.exe") != std::wstring::npos && il->exes.size() == 2, "launcher: bin\\scummvm.exe, which it names, is the game");
        CHECK(il && il->apis == ApiGL && il->route == Route::Addon64, "ScummVM: OpenGL (%s)", il ? ApiText(il->apis).c_str() : "-");
        if (il) e = InstallReShade(*il, "9.9.8");
        CHECK(il && e.empty() && il->reshadeDll.path.find(L"bin\\opengl32.dll") != std::wstring::npos, "ScummVM: ReShade as bin\\opengl32.dll (%s)", e.c_str());
        CHECK(dr && dr->exe.find(L"DllRenderer.exe") != std::wstring::npos, "a game whose renderer is a DLL next to it isn't taken for a launcher");
        CHECK(ul && ul->exe.find(L"UsedLauncher.exe") != std::wstring::npos, "a launcher with ReShade next to it stays as it was set up");
    }
    // CRT-Standalone and Film-Standalone, from copies as the download leaves them
    {
        auto put = [](const std::wstring &f, const std::string &t) { HANDLE h = CreateFileW(f.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr); DWORD n; WriteFile(h, t.data(), (DWORD)t.size(), &n, nullptr); CloseHandle(h); };
        auto get = [](const std::wstring &f) { std::string t; FILE *h = _wfopen(f.c_str(), L"rb"); char b[4096]; size_t n; if (h) { while ((n = fread(b, 1, 4096, h)) > 0) t.append(b, n); fclose(h); } return t; };
        const std::wstring fx = DataDir() + L"\\effects";
        for (const wchar_t *d : { L"", L"\\CRT-Standalone", L"\\CRT-Standalone\\90.6.1", L"\\Film-Standalone", L"\\Film-Standalone\\90.0.6" }) CreateDirectoryW((fx + d).c_str(), nullptr);
        const std::string crt = "#include \"ReShade.fxh\"\n/*\n    CRT-Standalone.fx  --  v90.6.1\n*/\ntechnique CRT_Standalone {}\n", film = "// no version here\ntechnique Film_Standalone {}\n";
        const std::string fxh0 = get(fx + L"\\ReShade.fxh"), l0 = LatestEffect(0), l1 = LatestEffect(1);
        put(fx + L"\\CRT-Standalone\\90.6.1\\CRT-Standalone.fx", crt);
        put(fx + L"\\Film-Standalone\\90.0.6\\Film-Standalone.fx", film);
        put(fx + L"\\ReShade.fxh", "namespace ReShade {}\n");
        SaveSetting(L"Latest_CRT-Standalone", L"90.6.1"); SaveSetting(L"Latest_Film-Standalone", L"90.0.6");
        Game *f = Find(all, "FxGame"), *sg = Find(all, "ShaderGame"), *none = Find(all, "HlGame");
        Detect(*f); Detect(*sg);
        const std::wstring d = f->root + L"\\reshade-shaders\\Shaders\\";
        CHECK(EffectsPossible(*f) && f->fx[0].path.empty() && !EffectsPossible(*none), "FxGame: shaders possible, none there; not without ReShade");
        e = InstallEffects(*f, 3);
        CHECK(e.empty() && f->fx[0].version == "90.6.1" && f->fx[1].version == "90.0.6" && f->fx[0].path == d + L"CRT-Standalone.fx", "FxGame: both added, versions %s and %s (%s)", f->fx[0].version.c_str(), f->fx[1].version.c_str(), e.c_str());
        CHECK(!get(d + L"ReShade.fxh").empty() && get(f->root + L"\\ReShade.ini").find("EffectSearchPaths=.\\reshade-shaders\\Shaders\\**") != std::string::npos, "FxGame: ReShade.fxh and the folder in ReShade.ini");
        e = Revert(*f);
        CHECK(e.empty() && f->fx[0].path.empty() && f->fx[1].path.empty() && get(d + L"ReShade.fxh").empty() && get(f->root + L"\\ReShade.ini").empty(), "FxGame: undo takes all of it out (%s)", e.c_str());
        // an older copy in a folder below, and the user's own ReShade.fxh
        const std::wstring sub = sg->shaderDir + L"\\mine\\";
        CreateDirectoryW(sg->shaderDir.c_str(), nullptr); CreateDirectoryW(sub.c_str(), nullptr);
        put(sub + L"CRT-Standalone.fx", "/* CRT-Standalone.fx  --  v1.5.0 */"); put(sub + L"ReShade.fxh", "own");
        put(sg->presetPath, get(sg->presetPath) + "[CRT-Standalone.fx]\r\nPreprocessorDefinitions=ENABLE_MASK=1,ENABLE_DECAY=1\r\n");
        const std::string preset = get(sg->presetPath);
        Detect(*sg);
        bool warned = false; for (auto &n : sg->notes) if (n.find("ENABLE_DECAY") != std::string::npos) warned = true;
        CHECK(sg->fx[0].version == "1.5.0" && EffectOutdated(*sg, 0) && warned, "ShaderGame: v1.5.0 found in a folder below, an update; its own BFI noticed");
        e = InstallEffects(*sg, 1);
        CHECK(e.empty() && sg->fx[0].path == sub + L"CRT-Standalone.fx" && sg->fx[0].version == "90.6.1" && !EffectOutdated(*sg, 0) && get(sub + L"ReShade.fxh") == "own" &&
              get(sg->shaderDir + L"\\ReShade.fxh").empty() && get(sg->presetPath) == preset, "ShaderGame: updated where it is, ReShade.fxh and the preset untouched (%s)", e.c_str());
        put(sub + L"CRT-Standalone.fx", "/* CRT-Standalone.fx  --  v91.0 */"); Detect(*sg);
        e = InstallEffects(*sg, 1);
        CHECK(e.empty() && sg->fx[0].version == "91.0", "ShaderGame: a newer copy of one's own is left alone");
        e = RemoveEffect(*sg, 0);
        CHECK(e.empty() && sg->fx[0].path.empty() && Revert(*sg).empty() && sg->fx[0].version == "91.0", "ShaderGame: removed, and put back by undo (%s)", e.c_str());
        // Vulkan: only with ReShade's layer on for the game
        CHECK(!EffectsPossible(*rd) && !InstallEffects(*rd, 1).empty(), "RDR2: no shaders without ReShade");
        SetReShadeVulkan(*rd, true, nullptr);
        e = InstallEffects(*rd, 1);
        CHECK(e.empty() && rd->fx[0].version == "90.6.1", "RDR2: added with ReShade's Vulkan layer on (%s)", e.c_str());
        DeleteFileW((fx + L"\\CRT-Standalone\\90.6.1\\CRT-Standalone.fx").c_str()); DeleteFileW((fx + L"\\Film-Standalone\\90.0.6\\Film-Standalone.fx").c_str());
        if (fxh0.empty()) DeleteFileW((fx + L"\\ReShade.fxh").c_str()); else put(fx + L"\\ReShade.fxh", fxh0);
        SaveSetting(L"Latest_CRT-Standalone", W(l0)); SaveSetting(L"Latest_Film-Standalone", W(l1));
    }
    printf(g_fail ? "\n%d FAILED\n" : "\nall passed\n", g_fail);
    return g_fail ? 1 : 0;
}
