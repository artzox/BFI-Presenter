// BFI Test Game -- a small Direct3D 12 "game" that hands its motion vectors and depth to a DLSS stand-in (nvngx.dll next to
// it, see nvngx_standin.cpp), so BFI Presenter's frame warp from the game's own motion can be tried on a known scene.
//
// Keys: F1 shows them all with what is set.
// Command line:  --check  draws a few frames without the clock and tests the motion vectors and depth against the pictures;
//                         result in check.txt, exit code 0 = all right.
//                --captest  starts the cap test (key P) at once and closes when it is done; --captest=10: ten times as fast, in a tiny window (to test the test).
// Copyright (C) 2026 artzox. SPDX-License-Identifier: GPL-3.0-or-later
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <mmsystem.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <vector>
#include <algorithm>
#include "scene.hlsl.h"

static const UINT kBuffers = 3;
static HWND g_hwnd;
static ID3D12Device *g_dev;
static ID3D12CommandQueue *g_queue;
static IDXGISwapChain3 *g_sc;
static ID3D12DescriptorHeap *g_rtvHeap, *g_srvHeap;
static UINT g_rtvSize;
static ID3D12Resource *g_bb[kBuffers], *g_colour, *g_mv, *g_depth, *g_out, *g_hudTex, *g_frame, *g_ib, *g_helpTex, *g_helpUp[kBuffers];     // sizes as the window
static ID3D12RootSignature *g_rs;
static ID3D12PipelineState *g_psScene, *g_psMotion, *g_psFrame, *g_psHud, *g_psHelp;
static ID3D12CommandAllocator *g_alloc[kBuffers];
static ID3D12GraphicsCommandList *g_list;
static ID3D12Fence *g_fence;
static UINT64 g_fenceVal[kBuffers], g_nextFence = 1;
static HANDLE g_fenceEvt;
static UINT g_w = 1600, g_h = 900;
static bool g_resize = false, g_fullscreen = false, g_vsync = true, g_paused = false, g_tearing = false, g_hud = true, g_motion = true, g_check = false;
// How the HUD is drawn, as games do it: 1 into a texture of its own, laid over the scene in the last pass (Unreal Engine);
// 2 into the frame after the scene's last full-screen pass, then one more pass to the back buffer; 3 onto the back buffer.
enum { kHudTexture = 1, kHudFrame = 2, kHudBackBuffer = 3 };
static int g_hudStyle = kHudTexture;
static const char *const kHudNames[] = { "", "1 own texture", "2 into the frame", "3 onto the back buffer" };
static UINT g_srvSize; static char g_ini[MAX_PATH];
static int g_speedIdx = 2, g_cap = 0;
static int g_scene = 1;                                                      // 1 street, 2 character, 3 the same with wrong vectors, 4 fence and turns
static const char *const kSceneNames[] = { "", "Street: a car ahead", "Character running", "Wrong vectors", "Fence and fast turns" };
static bool g_turns[5] = { true, true, true, true, true };                   // T, for each scene its own
#define g_turn g_turns[g_scene]
static float g_mouse = 0.0f;                                                 // how far the mouse went sideways since the last frame
static int g_scale = 67;                                                     // the vectors' and depth's size, % of the screen, as DLSS Quality / Performance
static bool g_shadow = true;   // the car's and the character's shadow on the ground
static bool g_smallVec = false, g_hitch = false, g_help = true, g_cut = false;   // g_cut: the picture jumps (another scene), told to DLSS as a reset
static UINT g_rw = 1, g_rh = 1, g_helpW = 0, g_helpH = 0;                    // that size in pixels; the options window's
static std::vector<UINT32> g_helpPix; static int g_helpVer = 0, g_helpUpVer[1] = {}; static bool g_helpFirst = true;
static const float kSpeeds[] = { 2, 5, 10, 18, 30 };                         // m/s
static const int kCaps[] = { 0, 30, 45, 60, 90 };
static RECT g_winRect;

// ---- The load: a GPU or CPU time per game frame that is known, to see which frame rate BFI Presenter's automatic cap settles on.
enum { kLoadOff, kLoadSteady, kLoadWave, kLoadAreas, kLoadSpikes, kLoadUneven, kLoadCount };
static const char *const kLoadNames[] = { "off", "steady", "slow wave", "new area every 20 s", "spikes", "uneven frames" };
static int g_load = kLoadOff, g_loadMs = 20; static bool g_loadCpu = false;
static ID3D12Resource *g_loadTex, *g_tsBuf; static ID3D12PipelineState *g_psLoad; static ID3D12QueryHeap *g_tsHeap; static double g_tsTick = 0;
static UINT g_loadUnits[kBuffers]; static double g_unitMs = 0, g_sceneMs = 0, g_gpuMs = 0;   // measured: one round of the load, the scene without it, all of the last frame
static std::vector<double> g_unitSeen;
// The cap test (P): the same loads one after the other, the same for every version and setting.
struct Step { const char *name; int load, ms; bool cpu; int secs; };
static const Step kSteps[] = {
    { "light, GPU 11 ms", kLoadSteady, 11, false, 25 }, { "GPU 18 ms", kLoadSteady, 18, false, 30 }, { "GPU 21 ms", kLoadSteady, 21, false, 30 },
    { "GPU 23 ms", kLoadSteady, 23, false, 30 }, { "GPU 26 ms", kLoadSteady, 26, false, 30 }, { "GPU 31 ms", kLoadSteady, 31, false, 30 },
    { "light again, GPU 14 ms", kLoadSteady, 14, false, 45 }, { "slow wave, GPU 15-25 ms", kLoadWave, 20, false, 80 }, { "new areas, GPU 12-30 ms", kLoadAreas, 20, false, 120 },
    { "spikes over GPU 16 ms", kLoadSpikes, 16, false, 40 }, { "CPU 23 ms, GPU light", kLoadSteady, 23, true, 40 }, { "uneven frames, GPU 16 ms", kLoadUneven, 16, false, 40 } };
static const int kStepCount = (int)(sizeof kSteps / sizeof *kSteps);
static int g_step = -1; static double g_testSpeed = 0;   // above 0: from the command line
static double g_stepT = 0; static bool g_testDone = false;
struct FrameLog { double t, want, gpu, cpu, dt; int step; UINT no; };
static std::vector<FrameLog> g_log;
static double LoadAt(int kind, double ms, double t, UINT frameNo)              // ms of work in a frame, t seconds into the load
{
    static const double area[] = { 1.0, 1.35, 0.8, 1.15, 0.6, 1.5 };
    switch (kind)
    {
    case kLoadOff: return 0.0;
    case kLoadWave: return ms * (1.0 + 0.25 * sin(t * 6.2831853 / 40.0));
    case kLoadAreas: return ms * area[(int)(t / 20.0) % 6];
    case kLoadSpikes: return fmod(t, 2.0) < 0.06 ? ms * 2.0 : ms;
    default: (void)frameNo; return ms;
    }
}

struct Constants { float cam[4], camP[4]; float tm[2]; float size[2]; float carZ, carZP; UINT frameNo, flags, scene; float runX, runXP, pad; };

// ---- the stand-in, through the names of the DLSS SDK
struct NgxParams { void *const *vt; };
struct NgxHandle { unsigned id; };
static int (*o_Alloc)(NgxParams **); static int (*o_Create)(ID3D12GraphicsCommandList *, int, NgxParams *, NgxHandle **);
static int (*o_Release)(NgxHandle *); static int (*o_Eval)(ID3D12GraphicsCommandList *, const NgxHandle *, const NgxParams *, void *);
static NgxParams *g_par; static NgxHandle *g_dlss;
static bool g_needFeature = true;
static void SetI(const char *n, int v) { ((void (*)(NgxParams *, const char *, int))g_par->vt[3])(g_par, n, v); }
static void SetU(const char *n, unsigned v) { ((void (*)(NgxParams *, const char *, unsigned))g_par->vt[4])(g_par, n, v); }
static void SetF(const char *n, float v) { ((void (*)(NgxParams *, const char *, float))g_par->vt[6])(g_par, n, v); }
static void SetR(const char *n, ID3D12Resource *v) { ((void (*)(NgxParams *, const char *, ID3D12Resource *))g_par->vt[1])(g_par, n, v); }

static void Fail(const char *what, HRESULT hr)
{
    char b[512];
    snprintf(b, sizeof b, "%s failed (0x%08lX).", what, (unsigned long)hr);
    if (g_check) { if (FILE *f = fopen("check.txt", "w")) { fprintf(f, "%s\n", b); fclose(f); } }
    else MessageBoxA(nullptr, b, "BFI Test Game", MB_ICONERROR);
    ExitProcess(2);
}
#define CHECK(x, what) do { HRESULT hr_ = (x); if (FAILED(hr_)) Fail(what, hr_); } while (0)

static void LoadStandIn()
{
    wchar_t p[MAX_PATH]; GetModuleFileNameW(nullptr, p, MAX_PATH);
    if (wchar_t *s = wcsrchr(p, L'\\')) wcscpy(s + 1, L"nvngx.dll");
    HMODULE m = LoadLibraryW(p);
    if (!m) Fail("Loading nvngx.dll (it belongs next to the program)", HRESULT_FROM_WIN32(GetLastError()));
    // Only the stand-in: a real nvngx.dll or another program's would need set-up this program doesn't do.
    if (!GetProcAddress(m, "BFITestGameStandIn")) Fail("nvngx.dll next to the program is not the test game's own: this", E_NOINTERFACE);
    *(void **)&o_Alloc = (void *)GetProcAddress(m, "NVSDK_NGX_D3D12_AllocateParameters");
    *(void **)&o_Create = (void *)GetProcAddress(m, "NVSDK_NGX_D3D12_CreateFeature");
    *(void **)&o_Release = (void *)GetProcAddress(m, "NVSDK_NGX_D3D12_ReleaseFeature");
    *(void **)&o_Eval = (void *)GetProcAddress(m, "NVSDK_NGX_D3D12_EvaluateFeature");
    if (!o_Alloc || !o_Create || !o_Release || !o_Eval || o_Alloc(&g_par) != 1) Fail("The DLSS stand-in", E_FAIL);
}

static void WaitIdle()
{
    const UINT64 v = g_nextFence++;
    g_queue->Signal(g_fence, v);
    if (g_fence->GetCompletedValue() < v) { g_fence->SetEventOnCompletion(v, g_fenceEvt); WaitForSingleObject(g_fenceEvt, INFINITE); }
}

static D3D12_CPU_DESCRIPTOR_HANDLE Rtv(UINT i) { auto h = g_rtvHeap->GetCPUDescriptorHandleForHeapStart(); h.ptr += (SIZE_T)i * g_rtvSize; return h; }
static ID3D12Resource *Tex(DXGI_FORMAT f, D3D12_RESOURCE_FLAGS fl, D3D12_RESOURCE_STATES st, const wchar_t *name, UINT w = 0, UINT h = 0)
{
    D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC d{}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w ? w : g_w; d.Height = h ? h : g_h; d.DepthOrArraySize = 1; d.MipLevels = 1;
    d.Format = f; d.SampleDesc.Count = 1; d.Flags = fl;
    ID3D12Resource *r = nullptr;
    CHECK(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, st, nullptr, IID_PPV_ARGS(&r)), "CreateCommittedResource");
    r->SetName(name);
    return r;
}
template <class T> static void Drop(T *&p) { if (p) { p->Release(); p = nullptr; } }

// ---- The options window: drawn with GDI into a picture, shown as a part of the HUD
static const char *OnOff(bool b) { return b ? "on" : "off"; }
static const double kLadder[] = { 30, 36, 40, 45, 48, 60 };                  // the rates the automatic cap has at a 60 Hz strobe
static double Holds(double ms) { double b = 0; for (double r : kLadder) if (ms <= 1000.0 / r) b = r; return b; }   // the highest one this load leaves time for
static void DrawHelp()
{
    char v[26][64]; int n = 0;
    struct Line { const char *key, *what; const char *val; } l[26]; memset(v, 0, sizeof v);
    auto Add = [&](const char *k, const char *w, const char *fmt, auto... a) { snprintf(v[n], sizeof v[n], fmt, a...); l[n] = { k, w, v[n] }; n++; };
    Add("1 - 4", "Scene", "%d  %s", g_scene, kSceneNames[g_scene]);
    Add("Up / Down", "Speed", "%.0f of 30", kSpeeds[g_speedIdx]);
    Add("T", g_scene == 1 ? "Camera looks round" : g_scene == 4 ? "Camera turned by" : "Camera follows him", "%s", g_scene == 4 ? (g_turn ? "itself" : "you: mouse, right stick") : OnOff(g_turn));
    Add("Space", "Pause", "%s", OnOff(g_paused));
    Add("C", "Frame rate cap", kCaps[g_cap] ? "%d fps" : "off", kCaps[g_cap]);
    Add("V", "VSync", "%s", OnOff(g_vsync));
    Add("J", "Hitch every 2 seconds", "%s", OnOff(g_hitch));
    Add("R", "Vectors' and depth's size", "%d%% of the screen", g_scale);
    Add("M", "Motion handed to DLSS", "%s", OnOff(g_motion));
    Add("X", "Vectors at 2/3 of their length", "%s", OnOff(g_smallVec));
    Add("S", "Shadows", "%s", OnOff(g_shadow));
    Add("H", "HUD", "%s", OnOff(g_hud));
    Add("U", "HUD drawn", "%s", kHudNames[g_hudStyle]);
    const double worst = g_load == kLoadWave ? 1.25 : g_load == kLoadAreas ? 1.5 : 1.0;
    if (g_step >= 0) Add("P", "Cap test", "%d of %d: %s", g_step + 1, kStepCount, kSteps[g_step].name);
    else Add("P", "Cap test", "%s", g_testDone ? "done: see BFITestGame_captest.txt" : "off");
    Add("L", "Load per frame", g_load ? "%s, holds %.0f fps" : "%s", kLoadNames[g_load], Holds(g_loadMs * worst));
    Add("Left / Right", "Its time", "%d ms on the %s (B: other)", g_loadMs, g_loadCpu ? "CPU" : "GPU");
    Add("F / F11", "Fullscreen", "%s", OnOff(g_fullscreen));
    Add("F1 / I", "This window", "%s", "close"); Add("Esc", "Quit", "%s", "");
    static const char *const look[][3] = { {},
        { "The road just under the bumper: a dark line there is a copy of the car.", "Try: Keep contact edges with the object, on and off.", "The shadow behind the car flickers: try Keep shadows with the object (S: no shadows)." },
        { "His outline, legs, hair and the thin blade against the trees.", "Try: Edge dilation 0, 1, 5; Self-tune; Soften uncertain fill; warp against interpolation.",
          "Behind him: background that warp has to make up and interpolation can show." },
        { "He is not in the vectors, as in some ports: he stutters or tears.", "Try: Measured motion where the game's is wrong. His outline should then run smoothly.", "T off: the camera stands still, his vectors are then all zero." },
        { "Thin bars, the screen's edges in a turn, and the moment a turn stops.", "Try: Ease off as the motion slows; Soften uncertain fill; the screen edge options.", "T: turn it yourself -- for Ease off on letting go, which goes by your mouse or stick." } };
    const int H = (int)g_helpH, W = (int)g_helpW, px = H / 29;
    BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    void *bits = nullptr; HDC dc = CreateCompatibleDC(nullptr); HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bm) { DeleteDC(dc); return; }
    HGDIOBJ ob = SelectObject(dc, bm);
    RECT all{ 0, 0, W, H }; HBRUSH bg = CreateSolidBrush(RGB(16, 19, 26)); FillRect(dc, &all, bg); DeleteObject(bg);
    auto Font = [&](int h, int w) { return CreateFontA(-h, 0, 0, 0, w, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Segoe UI"); };
    HFONT f = Font(px * 72 / 100, FW_NORMAL), fb = Font(px * 72 / 100, FW_BOLD), ft = Font(px, FW_BOLD);
    SetBkMode(dc, TRANSPARENT);
    int y = px * 7 / 10; const int x0 = px;
    auto Text = [&](HFONT h, COLORREF c, int x, const char *t, UINT fl = 0) { SelectObject(dc, h); SetTextColor(dc, c); RECT q{ x, y, W - px / 2, H }; const int k = DrawTextA(dc, t, -1, &q, DT_NOPREFIX | fl); return k; };
    Text(ft, RGB(255, 255, 255), x0, "BFI Test Game"); y += px * 17 / 10;
    for (int i = 0; i < n; i++)
    {
        Text(fb, RGB(255, 200, 90), x0, l[i].key); Text(f, RGB(210, 214, 222), x0 + W * 17 / 100, l[i].what); Text(fb, RGB(140, 220, 255), x0 + W * 56 / 100, l[i].val);
        y += px * 11 / 10;
    }
    y += px * 5 / 10; Text(fb, RGB(255, 255, 255), x0, "What to look at"); y += px * 11 / 10;
    for (const char *t : look[g_scene]) if (t && *t) y += Text(f, RGB(210, 214, 222), x0, t, DT_WORDBREAK) + px / 6;
    GdiFlush();
    g_helpPix.resize((size_t)W * H);
    for (size_t i = 0; i < g_helpPix.size(); i++) { const UINT32 c = ((UINT32 *)bits)[i]; g_helpPix[i] = 0xFF000000u | (c & 0xFF00u) | ((c >> 16) & 0xFFu) | ((c & 0xFFu) << 16); }
    SelectObject(dc, ob); DeleteObject(f); DeleteObject(fb); DeleteObject(ft); DeleteObject(bm); DeleteDC(dc);
    g_helpVer++;
}
static UINT HelpPitch() { return (g_helpW * 4 + 255) & ~255u; }
static void UploadHelp(UINT bi)                                            // on the game's list, before the HUD is drawn
{
    if (!g_help || !g_helpVer || g_helpUpVer[0] == g_helpVer) return;
    const UINT pitch = HelpPitch(); BYTE *m = nullptr; D3D12_RANGE none{ 0, 0 };
    CHECK(g_helpUp[bi]->Map(0, &none, (void **)&m), "Map");
    for (UINT y = 0; y < g_helpH; y++) memcpy(m + (size_t)y * pitch, &g_helpPix[(size_t)y * g_helpW], g_helpW * 4);
    g_helpUp[bi]->Unmap(0, nullptr);
    D3D12_RESOURCE_BARRIER b{}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = { g_helpTex, 0, g_helpFirst ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST };
    if (!g_helpFirst) g_list->ResourceBarrier(1, &b);
    D3D12_TEXTURE_COPY_LOCATION d{}, u{}; d.pResource = g_helpTex; d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    u.pResource = g_helpUp[bi]; u.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; u.PlacedFootprint.Footprint = { DXGI_FORMAT_R8G8B8A8_UNORM, g_helpW, g_helpH, 1, pitch };
    g_list->CopyTextureRegion(&d, 0, 0, 0, &u, nullptr);
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE; g_list->ResourceBarrier(1, &b);
    g_helpFirst = false; g_helpUpVer[0] = g_helpVer;
}

static void CreateSized()
{
    g_rw = std::max(1u, (g_w * g_scale + 50) / 100); g_rh = std::max(1u, (g_h * g_scale + 50) / 100);
    for (UINT i = 0; i < kBuffers; i++) { CHECK(g_sc->GetBuffer(i, IID_PPV_ARGS(&g_bb[i])), "GetBuffer"); g_dev->CreateRenderTargetView(g_bb[i], nullptr, Rtv(i)); }
    Drop(g_colour); Drop(g_mv); Drop(g_depth); Drop(g_out); Drop(g_hudTex); Drop(g_frame);
    g_colour = Tex(DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, L"scene");
    g_mv = Tex(DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, L"motion vectors", g_rw, g_rh);
    g_depth = Tex(DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, L"depth", g_rw, g_rh);
    g_out = Tex(DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, L"upscaler output");
    g_hudTex = Tex(DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, L"HUD texture");
    g_frame = Tex(DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, L"frame");
    // the options window: as high as most of the screen, sharp at every size
    g_helpH = std::max(200u, g_h * 86 / 100); g_helpW = std::min(g_w, std::min(g_helpH * 92 / 100, g_w * 45 / 100));
    Drop(g_helpTex); g_helpTex = Tex(DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST, L"options window", g_helpW, g_helpH);
    for (auto &u : g_helpUp)
    {
        Drop(u);
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC d{}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = (UINT64)HelpPitch() * g_helpH; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        CHECK(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&u)), "Upload buffer");
    }
    g_helpFirst = true; DrawHelp();
    g_dev->CreateRenderTargetView(g_hudTex, nullptr, Rtv(kBuffers + 3)); g_dev->CreateRenderTargetView(g_frame, nullptr, Rtv(kBuffers + 4));
    g_dev->CreateRenderTargetView(g_colour, nullptr, Rtv(kBuffers)); g_dev->CreateRenderTargetView(g_mv, nullptr, Rtv(kBuffers + 1)); g_dev->CreateRenderTargetView(g_depth, nullptr, Rtv(kBuffers + 2));
    D3D12_SHADER_RESOURCE_VIEW_DESC sv{}; sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sv.Texture2D.MipLevels = 1;
    ID3D12Resource *views[6] = { g_out, g_hudTex, g_frame, g_hudTex, g_helpTex, g_hudTex };   // three tables: t0 the picture, t1 the HUD texture
    for (int i = 0; i < 6; i++) { auto h = g_srvHeap->GetCPUDescriptorHandleForHeapStart(); h.ptr += (SIZE_T)i * g_srvSize; g_dev->CreateShaderResourceView(views[i], &sv, h); }
    g_needFeature = true;                                                  // a new size: the "DLSS" feature is made again, as games do
}

static void Resize()
{
    WaitIdle();
    for (UINT i = 0; i < kBuffers; i++) Drop(g_bb[i]);
    RECT rc; GetClientRect(g_hwnd, &rc);
    g_w = rc.right > 0 ? rc.right : 1; g_h = rc.bottom > 0 ? rc.bottom : 1;
    CHECK(g_sc->ResizeBuffers(kBuffers, g_w, g_h, DXGI_FORMAT_R8G8B8A8_UNORM, g_tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0), "ResizeBuffers");
    CreateSized();
}

static ID3DBlob *Compile(const char *entry, const char *target)
{
    ID3DBlob *b = nullptr, *e = nullptr;
    const HRESULT hr = D3DCompile(kHlsl, sizeof(kHlsl) - 1, "scene", nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e);
    if (FAILED(hr)) { static char t[400]; snprintf(t, sizeof t, "Shader %s: %.300s", entry, e ? (const char *)e->GetBufferPointer() : ""); Fail(t, hr); }
    if (e) e->Release();
    return b;
}
static void CreatePipelines()
{
    D3D12_DESCRIPTOR_RANGE rg{ D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0 };
    D3D12_ROOT_PARAMETER rp[3]{};
    rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; rp[0].Constants.Num32BitValues = sizeof(Constants) / 4;
    rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; rp[1].DescriptorTable.NumDescriptorRanges = 1; rp[1].DescriptorTable.pDescriptorRanges = &rg;
    rp[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; rp[2].Constants = { 1, 0, 8 };
    D3D12_ROOT_SIGNATURE_DESC rd{}; rd.NumParameters = 3; rd.pParameters = rp;
    ID3DBlob *b = nullptr, *e = nullptr;
    CHECK(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &b, &e), "Root signature");
    CHECK(g_dev->CreateRootSignature(0, b->GetBufferPointer(), b->GetBufferSize(), IID_PPV_ARGS(&g_rs)), "CreateRootSignature");
    b->Release();
    ID3DBlob *vs = Compile("VS", "vs_5_0"), *vsHud = Compile("VSHud", "vs_5_0");
    struct { const char *e; ID3D12PipelineState **p; UINT n; DXGI_FORMAT f[2]; } ps[6] = {
        { "PSScene", &g_psScene, 1, { DXGI_FORMAT_R8G8B8A8_UNORM } }, { "PSMotion", &g_psMotion, 2, { DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R32_FLOAT } },
        { "PSFrame", &g_psFrame, 1, { DXGI_FORMAT_R8G8B8A8_UNORM } }, { "PSHud", &g_psHud, 1, { DXGI_FORMAT_R8G8B8A8_UNORM } },
        { "PSHelp", &g_psHelp, 1, { DXGI_FORMAT_R8G8B8A8_UNORM } }, { "PSLoad", &g_psLoad, 1, { DXGI_FORMAT_R16G16_FLOAT } } };
    for (auto &x : ps)
    {
        ID3DBlob *p = Compile(x.e, "ps_5_0");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = g_rs; d.VS = { vs->GetBufferPointer(), vs->GetBufferSize() }; d.PS = { p->GetBufferPointer(), p->GetBufferSize() };
        for (auto &t : d.BlendState.RenderTarget) t.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        if (x.p == &g_psHud || x.p == &g_psHelp)
        {
            d.VS = { vsHud->GetBufferPointer(), vsHud->GetBufferSize() };
            auto &t = d.BlendState.RenderTarget[0]; t.BlendEnable = TRUE; t.SrcBlend = t.SrcBlendAlpha = D3D12_BLEND_ONE;
            t.DestBlend = t.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA; t.BlendOp = t.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        }
        d.SampleMask = ~0u; d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; d.NumRenderTargets = x.n; d.SampleDesc.Count = 1;
        for (UINT i = 0; i < x.n; i++) d.RTVFormats[i] = x.f[i];
        CHECK(g_dev->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(x.p)), x.e);
        p->Release();
    }
    vs->Release(); vsHud->Release();
    D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC bd{}; bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = 12; bd.Height = 1; bd.DepthOrArraySize = 1; bd.MipLevels = 1; bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    CHECK(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&g_ib)), "Index buffer");
    const UINT16 ix[6] = { 0, 1, 2, 2, 1, 3 }; void *m = nullptr; D3D12_RANGE none{ 0, 0 };
    CHECK(g_ib->Map(0, &none, &m), "Map"); memcpy(m, ix, sizeof ix); g_ib->Unmap(0, nullptr);
    // the load's target, and the clock on the GPU: three times a frame (its start, after the load, its end)
    g_loadTex = Tex(DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET, L"load", 512, 512);
    g_dev->CreateRenderTargetView(g_loadTex, nullptr, Rtv(kBuffers + 5));
    D3D12_QUERY_HEAP_DESC qh{}; qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qh.Count = 3 * kBuffers; UINT64 hz = 0;
    if (SUCCEEDED(g_queue->GetTimestampFrequency(&hz)) && hz && SUCCEEDED(g_dev->CreateQueryHeap(&qh, IID_PPV_ARGS(&g_tsHeap))))
    {
        g_tsTick = 1000.0 / (double)hz; hp.Type = D3D12_HEAP_TYPE_READBACK; bd.Width = 24 * kBuffers;
        CHECK(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&g_tsBuf)), "Timestamp buffer");
    }
}

static void Barrier(std::initializer_list<ID3D12Resource *> rs, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b)
{
    std::vector<D3D12_RESOURCE_BARRIER> v;
    for (auto r : rs) { D3D12_RESOURCE_BARRIER x{}; x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; x.Transition = { r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, a, b }; v.push_back(x); }
    g_list->ResourceBarrier((UINT)v.size(), v.data());
}
static void Pass(ID3D12PipelineState *p, UINT rtv, UINT n)
{
    D3D12_CPU_DESCRIPTOR_HANDLE h = Rtv(rtv);
    g_list->OMSetRenderTargets(n, &h, TRUE, nullptr);
    g_list->SetPipelineState(p);
    g_list->DrawInstanced(3, 1, 0, 0);
}

// The HUD into the target bound at rtv: each part a quad of its own (6 indices), as a game's HUD is drawn.
static void DrawHudParts(UINT frameNo, bool motion);
static void DrawHud(UINT rtv, UINT frameNo, bool motion)
{
    D3D12_CPU_DESCRIPTOR_HANDLE h = Rtv(rtv);
    g_list->OMSetRenderTargets(1, &h, TRUE, nullptr);
    g_list->SetPipelineState(g_psHud);
    D3D12_INDEX_BUFFER_VIEW iv{ g_ib->GetGPUVirtualAddress(), 12, DXGI_FORMAT_R16_UINT };
    g_list->IASetIndexBuffer(&iv);
    if (g_hud) DrawHudParts(frameNo, motion);
    if (g_help)
    {
        const float x = (float)(g_w - g_helpW - g_w / 60), y = (float)((g_h - g_helpH) / 2), k[8] = { x, y, x + g_helpW, y + g_helpH, 1, 1, 1, 0.94f };
        auto t = g_srvHeap->GetGPUDescriptorHandleForHeapStart(); t.ptr += (UINT64)4 * g_srvSize;
        g_list->SetPipelineState(g_psHelp); g_list->SetGraphicsRootDescriptorTable(1, t);
        g_list->SetGraphicsRoot32BitConstants(2, 8, k, 0);
        g_list->DrawIndexedInstanced(6, 1, 0, 0, 0);
    }
}
static void DrawHudParts(UINT frameNo, bool motion)
{
    const float u = g_h / 720.0f, W = g_w / u;                              // laid out for 720 lines
    auto Q = [&](float x, float y, float w, float hh, float r, float g, float b, float a = 1.0f)
    {
        const float k[8] = { roundf(x * u), roundf(y * u), std::max(roundf((x + w) * u), roundf(x * u) + 1), std::max(roundf((y + hh) * u), roundf(y * u) + 1), r, g, b, a };
        g_list->SetGraphicsRoot32BitConstants(2, 8, k, 0);
        g_list->DrawIndexedInstanced(6, 1, 0, 0, 0);
    };
    Q(W - 300, 40, 250, 110, 0.02f, 0.05f, 0.10f, 0.45f);                   // see-through panel with text lines
    Q(W - 286, 56, 90, 6, 1, 1, 1); Q(W - 286, 72, 200, 3, 1, 1, 1); Q(W - 286, 82, 170, 3, 1, 1, 1);
    Q(50, 610, 300, 60, 0.05f, 0.06f, 0.08f);                               // solid panel with the frame number in binary
    for (int b = 0; b < 10; b++) { const bool on = (frameNo >> b) & 1; Q(64.0f + b * 27, 626, 20, 28, on ? 0.95f : 0.2f, on ? 0.93f : 0.2f, on ? 0.85f : 0.22f); }
    Q(50, 40, 240, 12, 0.15f, 0.05f, 0.05f); Q(50, 40, 170, 12, 0.75f, 0.12f, 0.10f);   // health bar
    Q(W / 2 - 0.8f, 346, 1.6f, 28, 1, 1, 1); Q(W / 2 - 14, 359.2f, 28, 1.6f, 1, 1, 1);  // crosshair
    Q(310, 40, 12, 12, motion ? 0.1f : 0.95f, motion ? 0.85f : 0.1f, motion ? 0.2f : 0.1f);   // the stand-in: green in use, red not
}

// ---- the game: the car drives, the camera follows it (its distance swings a little) and looks left and right
struct World { double z = 0, t = 0, turn = 0, look = 0; };
static double RunX(double s) { return 7.63944 * asin(0.985 * sin(s * 0.1308997)); }     // where the character is after running s metres: there and back, 48 m
static void Camera(const World &w, float cam[4], float &carZ)
{
    if (g_scene >= 2)
    {
        // the character: the way he has run; the camera follows a little behind, or stands still
        const double s = w.z * (g_scene == 4 ? 0.15 : 0.4); carZ = (float)s;
        cam[0] = g_scene != 4 && g_turn ? (float)RunX(s - 0.7) : 0.0f; cam[1] = 1.45f; cam[2] = g_scene == 4 || !g_turn ? -5.2f : -3.9f; cam[3] = 0.0f;
        if (g_scene == 4)
        {
            // quick turns: 0.35 s one way, still for a second, back
            const double t = fmod(w.turn, 2.7), a = t < 0.35 ? t / 0.35 : t < 1.35 ? 1.0 : t < 1.7 ? 1.0 - (t - 1.35) / 0.35 : 0.0;
            cam[3] = g_turn ? (float)(0.9 * (a * a * (3 - 2 * a) - 0.5)) : (float)w.look;
        }
        return;
    }
    carZ = (float)w.z;
    cam[0] = (float)(0.9 * sin(w.turn * 0.45)); cam[1] = 1.7f; cam[2] = (float)(w.z - 6.0 - 0.8 * sin(w.t * 0.7)); cam[3] = (float)(0.14 * sin(w.turn * 0.9));
}

// The load on the GPU, about ms long with the scene: its rounds are measured on the GPU as it runs (its clock speed changes with the load).
static void Stamp(UINT bi, UINT i) { if (g_tsHeap) g_list->EndQuery(g_tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, bi * 3 + i); }
static void ReadStamps(UINT bi)                                             // the GPU is done with this buffer's last frame
{
    if (!g_tsBuf) return;
    UINT64 *q = nullptr; D3D12_RANGE rd{ bi * 24, bi * 24 + 24 }, none{ 0, 0 };
    if (FAILED(g_tsBuf->Map(0, &rd, (void **)&q))) return;
    const UINT64 a = q[bi * 3], b = q[bi * 3 + 1], c = q[bi * 3 + 2]; g_tsBuf->Unmap(0, &none);
    if (!a || b < a || c < b) return;
    g_gpuMs = (c - a) * g_tsTick;
    const double sc = (c - b) * g_tsTick; g_sceneMs = g_sceneMs > 0 ? g_sceneMs * 0.95 + sc * 0.05 : sc;
    if (g_loadUnits[bi])
    {
        // BFI Presenter's own GPU work can come between: the middle of the last 31, not the mean
        g_unitSeen.push_back((b - a) * g_tsTick / g_loadUnits[bi]); if (g_unitSeen.size() > 31) g_unitSeen.erase(g_unitSeen.begin());
        std::vector<double> v = g_unitSeen; std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end()); g_unitMs = v[v.size() / 2];
    }
}
static void Submit();
static void DrawLoad(UINT bi, double ms)
{
    // in rounds of the shader's loop: a few to begin with, then what was measured says, at most 4 times as many from frame to frame
    static double lastN = 10; double n = 0;
    if (ms > 0)
    {
        n = g_unitMs > 0 ? (ms - g_sceneMs) / g_unitMs : 40;
        n = floor(std::max(10.0, std::min(std::min(n, lastN * 4), 4.0e6))); lastN = n;
    }
    g_loadUnits[bi] = (UINT)n;
    Stamp(bi, 0);
    if (n > 0)
    {
        D3D12_VIEWPORT vp{ 0, 0, 512, 512, 0, 1 }; D3D12_RECT sr{ 0, 0, 512, 512 }; const UINT draws = (UINT)ceil(n / 400);
        // Handed to the GPU in pieces of about 1 ms, as games do (a pass here, a pass there). In one piece of 20 ms BFI Presenter's own work couldn't
        // get in between: it missed refreshes at loads where games at 98% leave it alone.
        const UINT pieces = std::max(1u, std::min(40u, (UINT)(ms + 0.5))), per = std::max(1u, (draws + pieces - 1) / pieces);
        auto State = [&]
        {
            g_list->RSSetViewports(1, &vp); g_list->RSSetScissorRects(1, &sr); g_list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            g_list->SetGraphicsRootSignature(g_rs);
        };
        State();
        for (UINT i = 0; i < draws; i++)
        {
            if (i && i % per == 0) { Submit(); CHECK(g_list->Reset(g_alloc[bi], nullptr), "Command list"); State(); }
            const float k[8] = { 0, 0, 0, 0, (float)std::min(400.0, n - i * 400.0), 0, 0, 0 };
            g_list->SetGraphicsRoot32BitConstants(2, 8, k, 0);
            Pass(g_psLoad, kBuffers + 5, 1);
            D3D12_RESOURCE_BARRIER b{}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition = { g_loadTex, 0, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE };
            g_list->ResourceBarrier(1, &b); std::swap(b.Transition.StateBefore, b.Transition.StateAfter); g_list->ResourceBarrier(1, &b);   // one after the other, not side by side
        }
    }
    Stamp(bi, 1);
}

static void DrawFrame(UINT bi, const World &now, const World &was, UINT frameNo, bool cut)
{
    // kept near 0: whole steps of the scenes' patterns (8 m; the way there and back) is taken off both frames alike, so the numbers stay exact
    World a = now, b = was; const double off = floor(a.z / 9600.0) * 9600.0; a.z -= off; b.z -= off;
    Constants c{}; Camera(a, c.cam, c.carZ); Camera(b, c.camP, c.carZP);
    c.tm[0] = (float)a.t; c.tm[1] = (float)b.t; c.size[0] = (float)g_w; c.size[1] = (float)g_h; c.frameNo = frameNo; bool motion = false; c.scene = (UINT)g_scene; c.flags = g_shadow ? 4u : 0u; c.runX = (float)RunX(c.carZ); c.runXP = (float)RunX(c.carZP);

    if (g_needFeature)
    {
        g_needFeature = false;
        if (g_dlss) { WaitIdle(); o_Release(g_dlss); g_dlss = nullptr; }
        SetU("CreationNodeMask", 1); SetU("VisibilityNodeMask", 1);
        SetU("Width", g_rw); SetU("Height", g_rh); SetU("OutWidth", g_w); SetU("OutHeight", g_h);
        SetI("PerfQualityValue", 5); SetI("DLSS.Feature.Create.Flags", (1 << 1) | (1 << 3));   // vectors at render size, depth reversed
        if (o_Create(g_list, 1, g_par, &g_dlss) != 1) Fail("The stand-in's CreateFeature", E_FAIL);
    }
    D3D12_VIEWPORT vp{ 0, 0, (float)g_w, (float)g_h, 0, 1 }; D3D12_RECT sr{ 0, 0, (LONG)g_w, (LONG)g_h };
    g_list->RSSetViewports(1, &vp); g_list->RSSetScissorRects(1, &sr); g_list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_list->SetDescriptorHeaps(1, &g_srvHeap); g_list->SetGraphicsRootSignature(g_rs);
    g_list->SetGraphicsRoot32BitConstants(0, sizeof(c) / 4, &c, 0);
    const auto NP = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, RT = D3D12_RESOURCE_STATE_RENDER_TARGET, UA = D3D12_RESOURCE_STATE_UNORDERED_ACCESS, PS = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    Barrier({ g_colour, g_mv, g_depth }, NP, RT);
    Pass(g_psScene, kBuffers, 1);
    // the vectors and depth at the render size, as with DLSS; the picture itself is drawn at the full size (a perfect upscaler)
    D3D12_VIEWPORT vr{ 0, 0, (float)g_rw, (float)g_rh, 0, 1 }; D3D12_RECT rr{ 0, 0, (LONG)g_rw, (LONG)g_rh };
    g_list->RSSetViewports(1, &vr); g_list->RSSetScissorRects(1, &rr);
    c.size[0] = (float)g_rw; c.size[1] = (float)g_rh; c.flags = g_scene == 3 ? 2u : 0u;
    g_list->SetGraphicsRoot32BitConstants(0, sizeof(c) / 4, &c, 0);
    Pass(g_psMotion, kBuffers + 1, 2);
    g_list->RSSetViewports(1, &vp); g_list->RSSetScissorRects(1, &sr);
    c.size[0] = (float)g_w; c.size[1] = (float)g_h; c.flags = 0;
    Barrier({ g_colour, g_mv, g_depth }, RT, NP);
    if (g_motion)
    {
        SetR("Color", g_colour); SetR("Output", g_out); SetR("MotionVectors", g_mv); SetR("Depth", g_depth);
        SetF("MV.Scale.X", g_smallVec ? 0.667f : 1.0f); SetF("MV.Scale.Y", g_smallVec ? 0.667f : 1.0f); SetF("Jitter.Offset.X", 0.0f); SetF("Jitter.Offset.Y", 0.0f);
        SetI("Reset", cut ? 1 : 0); SetU("DLSS.Render.Subrect.Dimensions.Width", g_rw); SetU("DLSS.Render.Subrect.Dimensions.Height", g_rh);
        if (o_Eval(g_list, g_dlss, g_par, nullptr) == 1) motion = true;
        // DLSS leaves its own state on the list: the game sets its again, also here
        g_list->SetDescriptorHeaps(1, &g_srvHeap); g_list->SetGraphicsRootSignature(g_rs); g_list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        g_list->RSSetViewports(1, &vp); g_list->RSSetScissorRects(1, &sr);
    }
    else
    {
        Barrier({ g_colour }, NP, D3D12_RESOURCE_STATE_COPY_SOURCE); Barrier({ g_out }, UA, D3D12_RESOURCE_STATE_COPY_DEST);
        g_list->CopyResource(g_out, g_colour);
        Barrier({ g_colour }, D3D12_RESOURCE_STATE_COPY_SOURCE, NP); Barrier({ g_out }, D3D12_RESOURCE_STATE_COPY_DEST, UA);
    }
    // the finished frame, and the HUD in one of the ways games draw it
    c.flags = g_hudStyle == kHudTexture ? 1u : 0u;
    g_list->SetGraphicsRoot32BitConstants(0, sizeof(c) / 4, &c, 0);
    D3D12_GPU_DESCRIPTOR_HANDLE outTab = g_srvHeap->GetGPUDescriptorHandleForHeapStart(), frameTab = outTab; frameTab.ptr += (UINT64)2 * g_srvSize;
    Barrier({ g_out }, UA, PS);
    UploadHelp(bi);
    if (g_hudStyle == kHudTexture)
    {
        const float none[4] = {};
        Barrier({ g_hudTex }, PS, RT);
        g_list->ClearRenderTargetView(Rtv(kBuffers + 3), none, 0, nullptr);
        if (g_hud || g_help) DrawHud(kBuffers + 3, frameNo, motion);
        Barrier({ g_hudTex }, RT, PS);
    }
    g_list->SetGraphicsRootDescriptorTable(1, outTab);                     // (after the HUD: its window has a table of its own)
    if (g_hudStyle == kHudFrame)
    {
        Barrier({ g_frame }, PS, RT);
        Pass(g_psFrame, kBuffers + 4, 1);
        if (g_hud || g_help) DrawHud(kBuffers + 4, frameNo, motion);
        Barrier({ g_frame }, RT, PS);
        g_list->SetGraphicsRootDescriptorTable(1, frameTab);
    }
    Barrier({ g_bb[bi] }, D3D12_RESOURCE_STATE_PRESENT, RT);
    Pass(g_psFrame, bi, 1);
    if (g_hudStyle == kHudBackBuffer && (g_hud || g_help)) DrawHud(bi, frameNo, motion);
    Barrier({ g_bb[bi] }, RT, D3D12_RESOURCE_STATE_PRESENT); Barrier({ g_out }, PS, UA);
}

static UINT Begin()
{
    const UINT bi = g_sc->GetCurrentBackBufferIndex();
    if (g_fence->GetCompletedValue() < g_fenceVal[bi]) { g_fence->SetEventOnCompletion(g_fenceVal[bi], g_fenceEvt); WaitForSingleObject(g_fenceEvt, INFINITE); }
    g_alloc[bi]->Reset(); g_list->Reset(g_alloc[bi], nullptr);
    return bi;
}
static void Submit() { CHECK(g_list->Close(), "Command list"); ID3D12CommandList *l[] = { g_list }; g_queue->ExecuteCommandLists(1, l); }

// ---- --check
static std::vector<BYTE> ReadBack(ID3D12Resource *r, D3D12_RESOURCE_STATES st)      // 4 bytes a pixel, rows packed
{
    const UINT w = (UINT)r->GetDesc().Width, h = r->GetDesc().Height, pitch = (w * 4 + 255) & ~255u;
    D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC d{}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = (UINT64)pitch * h; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource *rb = nullptr;
    CHECK(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rb)), "Readback buffer");
    WaitIdle(); g_alloc[0]->Reset(); g_list->Reset(g_alloc[0], nullptr);
    Barrier({ r }, st, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION a{}, b{};
    a.pResource = rb; a.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; a.PlacedFootprint.Footprint = { r->GetDesc().Format, w, h, 1, pitch };
    b.pResource = r; b.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    g_list->CopyTextureRegion(&a, 0, 0, 0, &b, nullptr);
    Barrier({ r }, D3D12_RESOURCE_STATE_COPY_SOURCE, st);
    Submit(); WaitIdle();
    std::vector<BYTE> v((size_t)w * 4 * h); BYTE *p = nullptr;
    CHECK(rb->Map(0, nullptr, (void **)&p), "Map");
    for (UINT y = 0; y < h; y++) memcpy(&v[(size_t)y * w * 4], p + (size_t)y * pitch, w * 4);
    rb->Unmap(0, nullptr); rb->Release();
    return v;
}
static float Half(UINT16 h)
{
    const int e = (h >> 10) & 31, m = h & 1023; const float s = (h & 0x8000) ? -1.0f : 1.0f;
    return e == 0 ? s * ldexpf((float)m, -24) : e == 31 ? s * 1e30f : s * ldexpf((float)(m + 1024), e - 25);
}
static void SaveBmp(const char *name, const std::vector<BYTE> &rgba)
{
    FILE *f = fopen(name, "wb"); if (!f) return;
    BITMAPFILEHEADER fh{}; BITMAPINFOHEADER ih{}; fh.bfType = 0x4D42; fh.bfOffBits = sizeof(fh) + sizeof(ih); fh.bfSize = fh.bfOffBits + g_w * g_h * 4;
    ih.biSize = sizeof(ih); ih.biWidth = (LONG)g_w; ih.biHeight = -(LONG)g_h; ih.biPlanes = 1; ih.biBitCount = 32;
    std::vector<BYTE> v = rgba; for (size_t i = 0; i < v.size(); i += 4) std::swap(v[i], v[i + 2]);
    fwrite(&fh, sizeof(fh), 1, f); fwrite(&ih, sizeof(ih), 1, f); fwrite(v.data(), 1, v.size(), f); fclose(f);
}
static int RunCheck()
{
    FILE *o = fopen("check.txt", "w"); if (!o) return 2;
    int bad = 0; g_help = false;
    for (int run = 0; run < 6; run++)
    {
    static const int sc[6] = { 2, 3, 4, 2, 1, 1 }, sz[6] = { 100, 100, 100, 50, 67, 100 };
    g_scene = sc[run]; g_scale = sz[run]; WaitIdle(); for (UINT i = 0; i < kBuffers; i++) Drop(g_bb[i]); CreateSized();
    fprintf(o, "-- scene %d (%s), vectors at %d%%\n", g_scene, kSceneNames[g_scene], g_scale);
    World w; w.z = 100; w.t = 3; w.turn = g_scene == 4 ? 2.8 : 1.2; World was = w;
    std::vector<BYTE> prev;
    for (int n = 0; n < (run == 5 ? 4 : 2); n++)
    {
        const UINT bi = Begin(); DrawFrame(bi, w, was, (UINT)n, n == 0); Submit(); g_sc->Present(0, 0); WaitIdle();
        const auto NP = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        const auto cur = ReadBack(g_colour, NP), mv = ReadBack(g_mv, NP), dp = ReadBack(g_depth, NP), out = ReadBack(g_out, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        if (out != cur) { bad++; fprintf(o, "frame %d: the stand-in's output is not the scene\n", n); }
        if (n)
        {
            // each pixel's vector must lead to the same thing in the frame before; the same without vectors, to compare
            double with = 0, without = 0, big = 0; size_t cnt = 0, wrong = 0, moved = 0; const float kx = (float)g_w / g_rw, ky = (float)g_h / g_rh;
            for (UINT y = 0; y < g_h; y++) for (UINT x = 0; x < g_w; x++)
            {
                const size_t i = ((size_t)y * g_w + x) * 4; UINT16 h[2];
                memcpy(h, &mv[((size_t)((y + 0.5f) / ky) * g_rw + (size_t)((x + 0.5f) / kx)) * 4], 4);
                const float mx = Half(h[0]) * kx, my = Half(h[1]) * ky, px = x + mx, py = y + my;
                big = std::max(big, (double)std::max(fabsf(mx), fabsf(my))); if (fabsf(mx) + fabsf(my) > 0.5f) moved++;
                if (px < 0 || py < 0 || px >= g_w - 1 || py >= g_h - 1) continue;
                const UINT x0 = (UINT)px, y0 = (UINT)py; const float fx = px - x0, fy = py - y0; double e = 0, e0 = 0;
                for (int k = 0; k < 3; k++)
                {
                    auto P = [&](UINT a, UINT b) { return (double)prev[((size_t)b * g_w + a) * 4 + k]; };
                    e += fabs((P(x0, y0) * (1 - fx) + P(x0 + 1, y0) * fx) * (1 - fy) + (P(x0, y0 + 1) * (1 - fx) + P(x0 + 1, y0 + 1) * fx) * fy - cur[i + k]) / 3;
                    e0 += fabs(P(x, y) - cur[i + k]) / 3;
                }
                with += e; without += e0; cnt++; if (e > 30) wrong++;
            }
            const double a = with / cnt, b = without / cnt, wr = 100.0 * wrong / cnt; static double right2 = 0;
            const bool meant = g_scene == 3;                                 // there the character's vectors have to be off
            if (run == 0) right2 = wr;
            const bool ok = meant ? wr > right2 + 0.3 : moved > (size_t)g_w * g_h / 2 && a < b * 0.6 && wr < (g_scale < 100 ? 8.0 : 4.0);
            if (!ok) bad++;
            fprintf(o, "frame %d: %s -- difference to the frame before %.2f with the vectors, %.2f without; %.2f%% of the pixels off%s; longest vector %.1f px\n", n, ok ? "right" : "WRONG", a, b, wr, meant ? " (more than in scene 2, as meant)" : "", big);
            if (n == 1) { char f[40]; snprintf(f, sizeof f, "check_scene%d_%d.bmp", g_scene, g_scale); SaveBmp(f, cur); }
            if (run == 5)
            {
                float dc, dt; memcpy(&dc, &dp[((size_t)(g_h * 0.65) * g_w + (size_t)(g_w * 0.40)) * 4], 4); memcpy(&dt, &dp[(size_t)(g_w / 2) * 4], 4);
                fprintf(o, "         depth: car %.4f (%.1f m), sky %.4f\n", dc, dc > 0 ? 0.1 / dc : 0.0, dt);
                if (!(dc > 0.012f && dc < 0.022f) || dt != 0.0f) { bad++; fprintf(o, "         depth WRONG\n"); }
            }
        }
        if (n == 3)
        {
            // the same frame with the HUD drawn each way: the same picture, and the HUD in it
            std::vector<BYTE> first; const int keep = g_hudStyle;
            for (int k = 0; k <= 3; k++)
            {
                g_hud = k > 0; g_hudStyle = k ? k : 3;                       // 0: no HUD
                const UINT b2 = Begin(); DrawFrame(b2, w, was, (UINT)n, false); Submit(); g_sc->Present(0, 0); WaitIdle();
                const auto v = ReadBack(g_bb[b2], D3D12_RESOURCE_STATE_PRESENT);
                size_t df = 0; if (k) for (size_t i = 0; i < v.size(); i += 4) { int m = 0; for (int j = 0; j < 3; j++) m = std::max(m, abs((int)v[i + j] - first[i + j])); if (m > (k == 1 ? 8 : 2)) df++; }
                const double pc = 100.0 * df / ((double)g_w * g_h); const bool ok = k == 0 || (k == 1 ? pc > 4 && pc < 8 : pc < 0.01);
                if (k) fprintf(o, "HUD drawn way %s: %s -- %.2f%% of the pixels differ from %s\n", kHudNames[k], ok ? "right" : "WRONG", pc, k == 1 ? "the frame without it" : "way 1");
                if (!ok) bad++;
                if (k < 2) first = v;
                if (k == 1) SaveBmp("check_frame.bmp", v);
            }
            // and the options window over it
            g_help = true; g_hudStyle = kHudTexture;
            for (int k = 1; k <= 4; k++)
            {
                g_scene = k; DrawHelp(); const UINT b3 = Begin(); DrawFrame(b3, w, was, (UINT)n, false); Submit(); g_sc->Present(0, 0); WaitIdle();
                char f[40]; snprintf(f, sizeof f, "check_window%d.bmp", k); SaveBmp(f, ReadBack(g_bb[b3], D3D12_RESOURCE_STATE_PRESENT));
            }
            g_hudStyle = keep; g_hud = true; g_help = false; g_scene = 1;
        }
        prev = cur; was = w; w.t += 1.0 / 60; w.turn += 1.0 / 60; w.z += 10.0 / 60;
    }
    }
    fprintf(o, "%s\n", bad ? "FAILED" : "all right"); fclose(o);
    return bad ? 1 : 0;
}

// ---- the cap test's result
static void WriteCapTest()
{
    char p[MAX_PATH]; strcpy(p, g_ini); char *e = strrchr(p, '\\'); if (!e) return;
    strcpy(e + 1, "BFITestGame_captest.csv");
    if (FILE *f = fopen(p, "w"))
    {
        fprintf(f, "time_s,frame,step,wanted_ms,gpu_ms,cpu_ms,since_last_ms\n");
        for (auto &x : g_log) fprintf(f, "%.4f,%u,%d,%.2f,%.2f,%.2f,%.3f\n", x.t, x.no, x.step + 1, x.want, x.gpu, x.cpu, x.dt);
        fclose(f);
    }
    strcpy(e + 1, "BFITestGame_captest.txt");
    FILE *f = fopen(p, "w"); if (!f) return;
    fprintf(f, "BFI Test Game (load in pieces): cap test, %ux%u, VSync %s\n\n", g_w, g_h, OnOff(g_vsync));
    fprintf(f, "%-26s %6s %9s %9s %8s %8s %8s %9s %7s\n", "load", "holds", "fps", "last 10s", "settled", "late", "changes", "GPU ms", "wanted");
    for (int k = 0; k < kStepCount; k++)
    {
        std::vector<FrameLog> v; for (auto &x : g_log) if (x.step == k) v.push_back(x);
        if (v.size() < 60) continue;
        const double t0 = v.front().t, t1 = v.back().t; double gpu = 0, want = 0, top = 0;
        for (auto &x : v) { gpu += x.gpu; want += x.want; top = std::max(top, x.want); }
        // the rate second by second; a change: the next second 2 fps away from what was held
        std::vector<double> r; std::vector<int> c((size_t)(t1 - t0) + 1); for (auto &x : v) c[(size_t)(x.t - t0)]++;
        for (size_t i = 0; i + 1 < c.size(); i++) r.push_back(c[i]);
        int chg = 0; double held = r.empty() ? 0 : r[0]; size_t since = 0;
        for (size_t i = 1; i + 1 < r.size(); i++) if (fabs(r[i] - held) > 2 && fabs(r[i + 1] - held) > 2) { chg++; held = r[i + 1]; since = i + 1; }
        double lastN = 0, lastS = 0; for (size_t i = r.size() > 10 ? r.size() - 10 : 0; i < r.size(); i++) { lastN += r[i]; lastS++; }
        // late: longer than 1.4 times the middle of the 15 frames round it
        size_t late = 0; for (size_t i = 7; i + 7 < v.size(); i++) { double m[15]; for (int j = 0; j < 15; j++) m[j] = v[i - 7 + j].dt; std::nth_element(m, m + 7, m + 15); if (v[i].dt > 1.4 * m[7]) late++; }
        const bool steady = kSteps[k].load == kLoadSteady || kSteps[k].load == kLoadUneven;
        char h[16] = "-", s[16] = "-"; if (steady) { snprintf(h, sizeof h, "%.0f", Holds(top)); snprintf(s, sizeof s, "%u s", (unsigned)since); }
        fprintf(f, "%-26s %6s %9.1f %9.1f %8s %6.1f %% %8d %9.1f %7.1f\n", kSteps[k].name, h, v.size() / std::max(0.1, t1 - t0), lastS ? lastN / lastS : 0, s, 100.0 * late / v.size(), chg, gpu / v.size(), want / v.size());
    }
    fprintf(f, "\nholds: the highest of 30, 36, 40, 45, 48 and 60 fps this load leaves time for. BFI Presenter's own work comes on top, and it\nkeeps some room, so one rate lower is right when the load nearly fills the frame.\n"
               "settled: when the rate last changed. late: frames that took over 1.4 times as long as those round them.\nGPU ms: measured, what BFI Presenter does in between included; wanted: what the test asked for.\n");
    fclose(f);
}
static void UpdateTitle(double fps)
{
    char t[200];
    snprintf(t, sizeof t, "BFI Test Game -- %.0f fps -- %d: %s -- F1: options", fps, g_scene, kSceneNames[g_scene]);
    SetWindowTextA(g_hwnd, t);
}
static void ToggleFullscreen()
{
    g_fullscreen = !g_fullscreen;
    if (g_fullscreen)
    {
        GetWindowRect(g_hwnd, &g_winRect);
        MONITORINFO mi{ sizeof(mi) }; GetMonitorInfoW(MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        SetWindowLongW(g_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(g_hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED);
    }
    else
    {
        SetWindowLongW(g_hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        SetWindowPos(g_hwnd, nullptr, g_winRect.left, g_winRect.top, g_winRect.right - g_winRect.left, g_winRect.bottom - g_winRect.top, SWP_FRAMECHANGED | SWP_NOZORDER);
    }
}
static const struct { const char *name; int *i; bool *b; int lo, hi; } kOptions[] = {   // kept for the next start
    { "Scene", &g_scene, nullptr, 1, 4 }, { "Speed", &g_speedIdx, nullptr, 0, 4 }, { "Hud", &g_hudStyle, nullptr, 1, 3 }, { "ShowHud", nullptr, &g_hud, 0, 1 }, { "Shadows", nullptr, &g_shadow, 0, 1 }, { "Load", &g_load, nullptr, 0, kLoadCount - 1 }, { "LoadMs", &g_loadMs, nullptr, 2, 60 }, { "LoadOnCpu", nullptr, &g_loadCpu, 0, 1 },
    { "Cap", &g_cap, nullptr, 0, 4 }, { "VectorSize", &g_scale, nullptr, 50, 100 }, { "VSync", nullptr, &g_vsync, 0, 1 }, { "Window", nullptr, &g_help, 0, 1 }, { "CameraScene1", nullptr, &g_turns[1], 0, 1 }, { "CameraScene2", nullptr, &g_turns[2], 0, 1 }, { "CameraScene3", nullptr, &g_turns[3], 0, 1 }, { "CameraScene4", nullptr, &g_turns[4], 0, 1 } };
static void SaveOptions()
{
    for (auto &o : kOptions) { char v[12]; snprintf(v, sizeof v, "%d", o.i ? *o.i : (int)*o.b); WritePrivateProfileStringA("TestGame", o.name, v, g_ini); }
}
static void LoadOptions()
{
    for (auto &o : kOptions)
    {
        const int now = o.i ? *o.i : (int)*o.b, v = std::max(o.lo, std::min(o.hi, (int)GetPrivateProfileIntA("TestGame", o.name, now, g_ini)));
        if (o.i) *o.i = v; else *o.b = v != 0;
    }
    if (g_scale != 67 && g_scale != 50) g_scale = 100;
}
// The right stick of an Xbox controller (or one that shows itself as one), -1..1, 0 without one.
static float StickX()
{
    struct Pad { DWORD packet; WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; } p{};
    static DWORD (WINAPI *get)(DWORD, Pad *) = nullptr; static bool tried = false; static double again = 0.0;
    if (!tried) { tried = true; if (HMODULE m = LoadLibraryA("xinput1_4.dll")) *(void **)&get = (void *)GetProcAddress(m, "XInputGetState"); }
    const double t = GetTickCount64() * 0.001;
    if (!get || t < again) return 0.0f;
    if (get(0, &p) != ERROR_SUCCESS) { again = t + 2.0; return 0.0f; }        // none: asked again every 2 s (asking is slow)
    const float x = p.rx / 32767.0f, dead = 0.2f;
    return fabsf(x) < dead ? 0.0f : (x - (x > 0 ? dead : -dead)) / (1.0f - dead);
}
static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m)
    {
    case WM_SIZE: if (w != SIZE_MINIMIZED) g_resize = true; return 0;
    case WM_INPUT:
    {
        RAWINPUT ri{}; UINT n = sizeof ri;
        if (GetRawInputData((HRAWINPUT)l, RID_INPUT, &ri, &n, sizeof(RAWINPUTHEADER)) != (UINT)-1 && ri.header.dwType == RIM_TYPEMOUSE && !(ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE))
            g_mouse += (float)ri.data.mouse.lLastX;
        break;                                                             // DefWindowProc cleans up
    }
    case WM_KEYDOWN:
        if (((l & (1 << 30)) && w != VK_LEFT && w != VK_RIGHT) || (GetKeyState(VK_CONTROL) & 0x8000)) return 0;  // held down: once; Ctrl+...: the presenter's keys
        switch (w)
        {
        case VK_ESCAPE: PostQuitMessage(0); break;
        case VK_F1: case 'I': g_help = !g_help; break;
        case '1': case '2': case '3': case '4': g_scene = (int)(w - '0'); g_cut = true; break;
        case VK_UP: if (g_speedIdx < 4) g_speedIdx++; break;
        case VK_DOWN: if (g_speedIdx > 0) g_speedIdx--; break;
        case 'T': g_turn = !g_turn; g_cut = true; break;
        case 'C': g_cap = (g_cap + 1) % 5; break;
        case 'L': g_load = (g_load + 1) % kLoadCount; g_step = -1; g_stepT = 0; break;
        case 'B': g_loadCpu = !g_loadCpu; g_step = -1; break;
        case VK_LEFT: g_loadMs = std::max(2, g_loadMs - 1); break;
        case VK_RIGHT: g_loadMs = std::min(60, g_loadMs + 1); break;
        case 'P': g_step = g_step >= 0 ? -1 : 0; g_stepT = 0; g_log.clear(); g_testDone = false; break;
        case 'J': g_hitch = !g_hitch; break;
        case 'R': g_scale = g_scale == 100 ? 67 : g_scale == 67 ? 50 : 100; g_resize = true; break;
        case 'X': g_smallVec = !g_smallVec; break;
        case 'S': g_shadow = !g_shadow; break;
        case 'H': g_hud = !g_hud; break;
        case 'U': g_hudStyle = g_hudStyle % 3 + 1; break;
        case 'M': g_motion = !g_motion; break;
        case 'V': g_vsync = !g_vsync; break;
        case 'F': case VK_F11: ToggleFullscreen(); break;
        case VK_SPACE: g_paused = !g_paused; break;
        default: return 0;
        }
        if (w != VK_ESCAPE) { SaveOptions(); if (g_helpW) DrawHelp(); }
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmd, int)
{
    g_check = wcsstr(cmd, L"--check") != nullptr;
    if (g_check) { g_w = 640; g_h = 360; }
    if (const wchar_t *a = wcsstr(cmd, L"--captest")) { g_step = 0; g_testSpeed = a[9] == L'=' ? std::max(1.0, wcstod(a + 10, nullptr)) : 1.0; if (g_testSpeed > 1) { g_w = 160; g_h = 90; } }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    LoadStandIn();
    GetModuleFileNameA(nullptr, g_ini, MAX_PATH - 16);
    if (char *e = strrchr(g_ini, '\\')) strcpy(e + 1, "BFITestGame.ini");
    if (!g_check) LoadOptions();
    WNDCLASSW wc{}; wc.lpfnWndProc = WndProc; wc.hInstance = inst; wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.lpszClassName = L"BFITestGame";
    RegisterClassW(&wc);
    RECT r{ 0, 0, (LONG)g_w, (LONG)g_h }; AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    g_hwnd = CreateWindowW(wc.lpszClassName, L"BFI Test Game", WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);

    IDXGIFactory4 *fac = nullptr;
    CHECK(CreateDXGIFactory2(0, IID_PPV_ARGS(&fac)), "CreateDXGIFactory2");
    CHECK(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&g_dev)), "D3D12CreateDevice");
    D3D12_COMMAND_QUEUE_DESC qd{}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    CHECK(g_dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&g_queue)), "CreateCommandQueue");
    IDXGIFactory5 *f5 = nullptr;
    if (SUCCEEDED(fac->QueryInterface(IID_PPV_ARGS(&f5))))
    {
        BOOL allow = FALSE;
        if (SUCCEEDED(f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow, sizeof allow))) g_tearing = allow != FALSE;
        f5->Release();
    }
    RECT rc; GetClientRect(g_hwnd, &rc); g_w = rc.right; g_h = rc.bottom;
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = g_w; sd.Height = g_h; sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.BufferCount = kBuffers; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sd.Flags = g_tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    IDXGISwapChain1 *sc1 = nullptr;
    CHECK(fac->CreateSwapChainForHwnd(g_queue, g_hwnd, &sd, nullptr, nullptr, &sc1), "CreateSwapChainForHwnd");
    CHECK(sc1->QueryInterface(IID_PPV_ARGS(&g_sc)), "IDXGISwapChain3");
    sc1->Release(); fac->MakeWindowAssociation(g_hwnd, DXGI_MWA_NO_ALT_ENTER); fac->Release();
    D3D12_DESCRIPTOR_HEAP_DESC hd{}; hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = kBuffers + 6;
    CHECK(g_dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&g_rtvHeap)), "CreateDescriptorHeap");
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; hd.NumDescriptors = 6; hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    CHECK(g_dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&g_srvHeap)), "CreateDescriptorHeap");
    g_rtvSize = g_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV); g_srvSize = g_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    for (UINT i = 0; i < kBuffers; i++) CHECK(g_dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_alloc[i])), "CreateCommandAllocator");
    CHECK(g_dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_alloc[0], nullptr, IID_PPV_ARGS(&g_list)), "CreateCommandList");
    g_list->Close();
    CHECK(g_dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence)), "CreateFence");
    g_fenceEvt = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    CreatePipelines(); CreateSized();
    if (g_check) return RunCheck();
    RAWINPUTDEVICE rid{ 1, 2, 0, g_hwnd }; RegisterRawInputDevices(&rid, 1, sizeof rid);     // the mouse, as games read it
    g_resize = true;                                                       // as in the motion test: BFI starts at the first resize

    LARGE_INTEGER fq, q; QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&q);
    auto Now = [&] { LARGE_INTEGER x; QueryPerformanceCounter(&x); return (double)x.QuadPart / fq.QuadPart; };
    double last = Now(), fpsT = last, due = last, fps = 0; int frames = 0; UINT frameNo = 0;
    World w, was; bool cut = true;
    timeBeginPeriod(1);
    MSG msg{};
    while (msg.message != WM_QUIT)
    {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); if (msg.message == WM_QUIT) break; }
        if (msg.message == WM_QUIT) break;
        if (IsIconic(g_hwnd)) { Sleep(20); continue; }
        if (g_resize) { g_resize = false; Resize(); cut = true; }
        if (kCaps[g_cap] && g_step < 0)                                      // the cap test runs without the game's own cap
        {
            const double step = 1.0 / kCaps[g_cap]; double n = Now();
            due += step; if (due < n - step || due > n + step) due = n;
            while ((n = Now()) < due) { if (due - n > 0.002) Sleep(1); else YieldProcessor(); }
        }
        const double t = Now(); double dt = t - last; last = t; if (dt > 0.25) { dt = 0.25; cut = true; }
        was = w;
        if (!g_paused) { w.t += dt; w.z += dt * kSpeeds[g_speedIdx]; if (g_turn || g_scene == 4) w.turn += dt; }
        if (g_scene == 4 && !g_turn) w.look = std::max(-1.1, std::min(1.1, w.look + g_mouse * 0.0012 + StickX() * 2.4 * dt));   // rad, rad/s
        g_mouse = 0.0f;
        if (g_hitch && floor(t / 2.0) != floor((t - dt) / 2.0)) Sleep(45);      // a frame that comes late, as when a game loads something
        // the load of this frame: the cap test's step, or the one set by hand
        if (g_step >= 0)
        {
            if (!g_stepT) g_stepT = t;
            if (t - g_stepT >= kSteps[g_step].secs / (g_testSpeed > 0 ? g_testSpeed : 1.0)) { g_stepT = t; if (++g_step >= kStepCount) { g_step = -1; g_testDone = true; WriteCapTest(); if (g_testSpeed > 0) PostQuitMessage(0); } if (g_helpW) DrawHelp(); }
        }
        else if (!g_stepT) g_stepT = t;
        const bool test = g_step >= 0, onCpu = test ? kSteps[g_step].cpu : g_loadCpu; const int kind = test ? kSteps[g_step].load : g_load;
        const double ms = LoadAt(kind, test ? kSteps[g_step].ms : g_loadMs, t - g_stepT, frameNo), c0 = Now();
        const double cpu = (onCpu ? ms : 0.0) + (kind == kLoadUneven && (frameNo & 1) ? 7.0 : 0.0);   // uneven: every other frame starts 7 ms later
        while ((Now() - c0) * 1000.0 < cpu) YieldProcessor();
        if (test) g_log.push_back({ t, ms, g_gpuMs, (Now() - c0) * 1000.0, dt * 1000.0, g_step, frameNo + 1 });
        const UINT bi = Begin(); ReadStamps(bi); DrawLoad(bi, onCpu ? 0.0 : ms);
        DrawFrame(bi, w, was, ++frameNo, cut || g_cut);
        Stamp(bi, 2); if (g_tsHeap) g_list->ResolveQueryData(g_tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, bi * 3, 3, g_tsBuf, bi * 24); cut = g_cut = false;
        Submit();
        g_sc->Present(g_vsync ? 1 : 0, (!g_vsync && g_tearing) ? DXGI_PRESENT_ALLOW_TEARING : 0);
        g_fenceVal[bi] = g_nextFence; g_queue->Signal(g_fence, g_nextFence++);
        frames++; if (t - fpsT >= 0.5) { fps = frames / (t - fpsT); frames = 0; fpsT = t; UpdateTitle(fps); }
    }
    WaitIdle();
    timeEndPeriod(1);
    return 0;
}
