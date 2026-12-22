// BFI Test Game -- a small Direct3D 12 "game" that hands its motion vectors and depth to a DLSS stand-in (nvngx.dll next to
// it, see nvngx_standin.cpp), so BFI Presenter's frame warp from the game's own motion can be tried on a known scene.
//
// Keys:  Up/Down  speed      T  camera turns      C  frame rate cap      H  HUD       U  how the HUD is drawn (1-3)
//             M  motion to the stand-in on/off
//        V  VSync            F / F11  fullscreen  Space  pause           Esc  quit
// Command line:  --check  draws a few frames without the clock and tests the motion vectors and depth against the pictures;
//                         result in check.txt, exit code 0 = all right.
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
static ID3D12Resource *g_bb[kBuffers], *g_scene, *g_mv, *g_depth, *g_out, *g_hudTex, *g_frame, *g_ib;     // sizes as the window
static ID3D12RootSignature *g_rs;
static ID3D12PipelineState *g_psScene, *g_psMotion, *g_psFrame, *g_psHud;
static ID3D12CommandAllocator *g_alloc[kBuffers];
static ID3D12GraphicsCommandList *g_list;
static ID3D12Fence *g_fence;
static UINT64 g_fenceVal[kBuffers], g_nextFence = 1;
static HANDLE g_fenceEvt;
static UINT g_w = 1600, g_h = 900;
static bool g_resize = false, g_fullscreen = false, g_vsync = true, g_paused = false, g_tearing = false, g_turn = true, g_hud = true, g_motion = true, g_check = false;
// How the HUD is drawn, as games do it: 1 into a texture of its own, laid over the scene in the last pass (Unreal Engine);
// 2 into the frame after the scene's last full-screen pass, then one more pass to the back buffer; 3 onto the back buffer.
enum { kHudTexture = 1, kHudFrame = 2, kHudBackBuffer = 3 };
static int g_hudStyle = kHudTexture;
static const char *const kHudNames[] = { "", "1 own texture", "2 into the frame", "3 onto the back buffer" };
static UINT g_srvSize; static char g_ini[MAX_PATH];
static int g_speedIdx = 2, g_cap = 0;
static const float kSpeeds[] = { 2, 5, 10, 18, 30 };                         // m/s
static const int kCaps[] = { 0, 30, 45, 60, 90 };
static RECT g_winRect;

struct Constants { float cam[4], camP[4]; float tm[2]; float size[2]; float carZ, carZP; UINT frameNo, flags; };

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
static ID3D12Resource *Tex(DXGI_FORMAT f, D3D12_RESOURCE_FLAGS fl, D3D12_RESOURCE_STATES st, const wchar_t *name)
{
    D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC d{}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = g_w; d.Height = g_h; d.DepthOrArraySize = 1; d.MipLevels = 1;
    d.Format = f; d.SampleDesc.Count = 1; d.Flags = fl;
    ID3D12Resource *r = nullptr;
    CHECK(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, st, nullptr, IID_PPV_ARGS(&r)), "CreateCommittedResource");
    r->SetName(name);
    return r;
}
template <class T> static void Drop(T *&p) { if (p) { p->Release(); p = nullptr; } }

static void CreateSized()
{
    for (UINT i = 0; i < kBuffers; i++) { CHECK(g_sc->GetBuffer(i, IID_PPV_ARGS(&g_bb[i])), "GetBuffer"); g_dev->CreateRenderTargetView(g_bb[i], nullptr, Rtv(i)); }
    Drop(g_scene); Drop(g_mv); Drop(g_depth); Drop(g_out); Drop(g_hudTex); Drop(g_frame);
    g_scene = Tex(DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, L"scene");
    g_mv = Tex(DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, L"motion vectors");
    g_depth = Tex(DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, L"depth");
    g_out = Tex(DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, L"upscaler output");
    g_hudTex = Tex(DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, L"HUD texture");
    g_frame = Tex(DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, L"frame");
    g_dev->CreateRenderTargetView(g_hudTex, nullptr, Rtv(kBuffers + 3)); g_dev->CreateRenderTargetView(g_frame, nullptr, Rtv(kBuffers + 4));
    g_dev->CreateRenderTargetView(g_scene, nullptr, Rtv(kBuffers)); g_dev->CreateRenderTargetView(g_mv, nullptr, Rtv(kBuffers + 1)); g_dev->CreateRenderTargetView(g_depth, nullptr, Rtv(kBuffers + 2));
    D3D12_SHADER_RESOURCE_VIEW_DESC sv{}; sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sv.Texture2D.MipLevels = 1;
    ID3D12Resource *views[4] = { g_out, g_hudTex, g_frame, g_hudTex };         // two tables: t0 the picture, t1 the HUD texture
    for (int i = 0; i < 4; i++) { auto h = g_srvHeap->GetCPUDescriptorHandleForHeapStart(); h.ptr += (SIZE_T)i * g_srvSize; g_dev->CreateShaderResourceView(views[i], &sv, h); }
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
    struct { const char *e; ID3D12PipelineState **p; UINT n; DXGI_FORMAT f[2]; } ps[4] = {
        { "PSScene", &g_psScene, 1, { DXGI_FORMAT_R8G8B8A8_UNORM } }, { "PSMotion", &g_psMotion, 2, { DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R32_FLOAT } },
        { "PSFrame", &g_psFrame, 1, { DXGI_FORMAT_R8G8B8A8_UNORM } }, { "PSHud", &g_psHud, 1, { DXGI_FORMAT_R8G8B8A8_UNORM } } };
    for (auto &x : ps)
    {
        ID3DBlob *p = Compile(x.e, "ps_5_0");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = g_rs; d.VS = { vs->GetBufferPointer(), vs->GetBufferSize() }; d.PS = { p->GetBufferPointer(), p->GetBufferSize() };
        for (auto &t : d.BlendState.RenderTarget) t.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        if (x.p == &g_psHud)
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
static void DrawHud(UINT rtv, UINT frameNo, bool motion)
{
    D3D12_CPU_DESCRIPTOR_HANDLE h = Rtv(rtv);
    g_list->OMSetRenderTargets(1, &h, TRUE, nullptr);
    g_list->SetPipelineState(g_psHud);
    D3D12_INDEX_BUFFER_VIEW iv{ g_ib->GetGPUVirtualAddress(), 12, DXGI_FORMAT_R16_UINT };
    g_list->IASetIndexBuffer(&iv);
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
struct World { double z = 0, t = 0, turn = 0; };
static void Camera(const World &w, float cam[4], float &carZ)
{
    carZ = (float)w.z;
    cam[0] = (float)(0.9 * sin(w.turn * 0.45)); cam[1] = 1.7f; cam[2] = (float)(w.z - 6.0 - 0.8 * sin(w.t * 0.7)); cam[3] = (float)(0.14 * sin(w.turn * 0.9));
}

static void DrawFrame(UINT bi, const World &now, const World &was, UINT frameNo, bool cut)
{
    // kept near 0: one step of the street's pattern (8 m) is taken off both frames alike, so the numbers stay exact
    World a = now, b = was; const double off = floor(a.z / 8000.0) * 8000.0; a.z -= off; b.z -= off;
    Constants c{}; Camera(a, c.cam, c.carZ); Camera(b, c.camP, c.carZP);
    c.tm[0] = (float)a.t; c.tm[1] = (float)b.t; c.size[0] = (float)g_w; c.size[1] = (float)g_h; c.frameNo = frameNo; bool motion = false;

    if (g_needFeature)
    {
        g_needFeature = false;
        if (g_dlss) { WaitIdle(); o_Release(g_dlss); g_dlss = nullptr; }
        SetU("CreationNodeMask", 1); SetU("VisibilityNodeMask", 1);
        SetU("Width", g_w); SetU("Height", g_h); SetU("OutWidth", g_w); SetU("OutHeight", g_h);
        SetI("PerfQualityValue", 5); SetI("DLSS.Feature.Create.Flags", (1 << 1) | (1 << 3));   // vectors at render size, depth reversed
        if (o_Create(g_list, 1, g_par, &g_dlss) != 1) Fail("The stand-in's CreateFeature", E_FAIL);
    }
    D3D12_VIEWPORT vp{ 0, 0, (float)g_w, (float)g_h, 0, 1 }; D3D12_RECT sr{ 0, 0, (LONG)g_w, (LONG)g_h };
    g_list->RSSetViewports(1, &vp); g_list->RSSetScissorRects(1, &sr); g_list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_list->SetDescriptorHeaps(1, &g_srvHeap); g_list->SetGraphicsRootSignature(g_rs);
    g_list->SetGraphicsRoot32BitConstants(0, sizeof(c) / 4, &c, 0);
    const auto NP = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, RT = D3D12_RESOURCE_STATE_RENDER_TARGET, UA = D3D12_RESOURCE_STATE_UNORDERED_ACCESS, PS = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    Barrier({ g_scene, g_mv, g_depth }, NP, RT);
    Pass(g_psScene, kBuffers, 1); Pass(g_psMotion, kBuffers + 1, 2);
    Barrier({ g_scene, g_mv, g_depth }, RT, NP);
    if (g_motion)
    {
        SetR("Color", g_scene); SetR("Output", g_out); SetR("MotionVectors", g_mv); SetR("Depth", g_depth);
        SetF("MV.Scale.X", 1.0f); SetF("MV.Scale.Y", 1.0f); SetF("Jitter.Offset.X", 0.0f); SetF("Jitter.Offset.Y", 0.0f);
        SetI("Reset", cut ? 1 : 0); SetU("DLSS.Render.Subrect.Dimensions.Width", g_w); SetU("DLSS.Render.Subrect.Dimensions.Height", g_h);
        if (o_Eval(g_list, g_dlss, g_par, nullptr) == 1) motion = true;
        // DLSS leaves its own state on the list: the game sets its again, also here
        g_list->SetDescriptorHeaps(1, &g_srvHeap); g_list->SetGraphicsRootSignature(g_rs); g_list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        g_list->RSSetViewports(1, &vp); g_list->RSSetScissorRects(1, &sr);
    }
    else
    {
        Barrier({ g_scene }, NP, D3D12_RESOURCE_STATE_COPY_SOURCE); Barrier({ g_out }, UA, D3D12_RESOURCE_STATE_COPY_DEST);
        g_list->CopyResource(g_out, g_scene);
        Barrier({ g_scene }, D3D12_RESOURCE_STATE_COPY_SOURCE, NP); Barrier({ g_out }, D3D12_RESOURCE_STATE_COPY_DEST, UA);
    }
    // the finished frame, and the HUD in one of the ways games draw it
    c.flags = g_hudStyle == kHudTexture ? 1u : 0u;
    g_list->SetGraphicsRoot32BitConstants(0, sizeof(c) / 4, &c, 0);
    D3D12_GPU_DESCRIPTOR_HANDLE outTab = g_srvHeap->GetGPUDescriptorHandleForHeapStart(), frameTab = outTab; frameTab.ptr += (UINT64)2 * g_srvSize;
    Barrier({ g_out }, UA, PS);
    if (g_hudStyle == kHudTexture)
    {
        const float none[4] = {};
        Barrier({ g_hudTex }, PS, RT);
        g_list->ClearRenderTargetView(Rtv(kBuffers + 3), none, 0, nullptr);
        if (g_hud) DrawHud(kBuffers + 3, frameNo, motion);
        Barrier({ g_hudTex }, RT, PS);
    }
    g_list->SetGraphicsRootDescriptorTable(1, outTab);
    if (g_hudStyle == kHudFrame)
    {
        Barrier({ g_frame }, PS, RT);
        Pass(g_psFrame, kBuffers + 4, 1);
        if (g_hud) DrawHud(kBuffers + 4, frameNo, motion);
        Barrier({ g_frame }, RT, PS);
        g_list->SetGraphicsRootDescriptorTable(1, frameTab);
    }
    Barrier({ g_bb[bi] }, D3D12_RESOURCE_STATE_PRESENT, RT);
    Pass(g_psFrame, bi, 1);
    if (g_hudStyle == kHudBackBuffer && g_hud) DrawHud(bi, frameNo, motion);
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
    const UINT pitch = (g_w * 4 + 255) & ~255u;
    D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC d{}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = (UINT64)pitch * g_h; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource *rb = nullptr;
    CHECK(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rb)), "Readback buffer");
    WaitIdle(); g_alloc[0]->Reset(); g_list->Reset(g_alloc[0], nullptr);
    Barrier({ r }, st, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION a{}, b{};
    a.pResource = rb; a.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; a.PlacedFootprint.Footprint = { r->GetDesc().Format, g_w, g_h, 1, pitch };
    b.pResource = r; b.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    g_list->CopyTextureRegion(&a, 0, 0, 0, &b, nullptr);
    Barrier({ r }, D3D12_RESOURCE_STATE_COPY_SOURCE, st);
    Submit(); WaitIdle();
    std::vector<BYTE> v((size_t)g_w * 4 * g_h); BYTE *p = nullptr;
    CHECK(rb->Map(0, nullptr, (void **)&p), "Map");
    for (UINT y = 0; y < g_h; y++) memcpy(&v[(size_t)y * g_w * 4], p + (size_t)y * pitch, g_w * 4);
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
    int bad = 0;
    World w; w.z = 100; w.t = 3; w.turn = 1.2; World was = w;
    std::vector<BYTE> prev;
    for (int n = 0; n < 4; n++)
    {
        const UINT bi = Begin(); DrawFrame(bi, w, was, (UINT)n, n == 0); Submit(); g_sc->Present(0, 0); WaitIdle();
        const auto NP = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        const auto cur = ReadBack(g_scene, NP), mv = ReadBack(g_mv, NP), dp = ReadBack(g_depth, NP), out = ReadBack(g_out, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        if (out != cur) { bad++; fprintf(o, "frame %d: the stand-in's output is not the scene\n", n); }
        if (n)
        {
            // each pixel's vector must lead to the same thing in the frame before; the same without vectors, to compare
            double with = 0, without = 0, big = 0; size_t cnt = 0, wrong = 0, moved = 0;
            for (UINT y = 0; y < g_h; y++) for (UINT x = 0; x < g_w; x++)
            {
                const size_t i = ((size_t)y * g_w + x) * 4; UINT16 h[2]; memcpy(h, &mv[i], 4);
                const float mx = Half(h[0]), my = Half(h[1]), px = x + mx, py = y + my;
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
            const double a = with / cnt, b = without / cnt, wr = 100.0 * wrong / cnt;
            const bool ok = moved > (size_t)g_w * g_h / 2 && a < b * 0.5 && wr < 3.0;
            if (!ok) bad++;
            fprintf(o, "frame %d: %s -- difference to the frame before %.2f with the vectors, %.2f without; %.2f%% of the pixels off; longest vector %.1f px\n", n, ok ? "right" : "WRONG", a, b, wr, big);
            float dc, dt; memcpy(&dc, &dp[((size_t)(g_h * 0.65) * g_w + (size_t)(g_w * 0.40)) * 4], 4); memcpy(&dt, &dp[(size_t)(g_w / 2) * 4], 4);
            fprintf(o, "         depth: car %.4f (%.1f m), sky %.4f\n", dc, dc > 0 ? 0.1 / dc : 0.0, dt);
            if (!(dc > 0.012f && dc < 0.022f) || dt != 0.0f) { bad++; fprintf(o, "         depth WRONG\n"); }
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
            g_hudStyle = keep; g_hud = true;
        }
        prev = cur; was = w; w.t += 1.0 / 60; w.turn += 1.0 / 60; w.z += 10.0 / 60;
    }
    fprintf(o, "%s\n", bad ? "FAILED" : "all right"); fclose(o);
    return bad ? 1 : 0;
}

static void UpdateTitle(double fps)
{
    char t[300], cap[16]; snprintf(cap, sizeof cap, kCaps[g_cap] ? "%d" : "off", kCaps[g_cap]);
    snprintf(t, sizeof t, "BFI Test Game -- %.0f fps, %.0f m/s, cap %s, VSync %s, motion %s, HUD %s%s   [arrows, T, C, H, U, M, V, F, Space]",
             fps, kSpeeds[g_speedIdx], cap, g_vsync ? "on" : "off", g_motion ? "on" : "off", g_hud ? kHudNames[g_hudStyle] : "off", g_paused ? " (paused)" : "");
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
static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m)
    {
    case WM_SIZE: if (w != SIZE_MINIMIZED) g_resize = true; return 0;
    case WM_KEYDOWN:
        if (l & (1 << 30)) return 0;                                       // held down: once
        switch (w)
        {
        case VK_ESCAPE: PostQuitMessage(0); break;
        case VK_UP: if (g_speedIdx < 4) g_speedIdx++; break;
        case VK_DOWN: if (g_speedIdx > 0) g_speedIdx--; break;
        case 'T': g_turn = !g_turn; break;
        case 'C': g_cap = (g_cap + 1) % 5; break;
        case 'H': g_hud = !g_hud; break;
        case 'U': g_hudStyle = g_hudStyle % 3 + 1; { char v[4]; snprintf(v, sizeof v, "%d", g_hudStyle); WritePrivateProfileStringA("TestGame", "Hud", v, g_ini); } break;
        case 'M': g_motion = !g_motion; break;
        case 'V': g_vsync = !g_vsync; break;
        case 'F': case VK_F11: ToggleFullscreen(); break;
        case VK_SPACE: g_paused = !g_paused; break;
        }
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmd, int)
{
    g_check = wcsstr(cmd, L"--check") != nullptr;
    if (g_check) { g_w = 640; g_h = 360; }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    LoadStandIn();
    GetModuleFileNameA(nullptr, g_ini, MAX_PATH - 16);
    if (char *e = strrchr(g_ini, '\\')) strcpy(e + 1, "BFITestGame.ini");
    if (!g_check) { g_hudStyle = (int)GetPrivateProfileIntA("TestGame", "Hud", kHudTexture, g_ini); if (g_hudStyle < 1 || g_hudStyle > 3) g_hudStyle = kHudTexture; }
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
    D3D12_DESCRIPTOR_HEAP_DESC hd{}; hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = kBuffers + 5;
    CHECK(g_dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&g_rtvHeap)), "CreateDescriptorHeap");
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; hd.NumDescriptors = 4; hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    CHECK(g_dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&g_srvHeap)), "CreateDescriptorHeap");
    g_rtvSize = g_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV); g_srvSize = g_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    for (UINT i = 0; i < kBuffers; i++) CHECK(g_dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_alloc[i])), "CreateCommandAllocator");
    CHECK(g_dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_alloc[0], nullptr, IID_PPV_ARGS(&g_list)), "CreateCommandList");
    g_list->Close();
    CHECK(g_dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence)), "CreateFence");
    g_fenceEvt = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    CreatePipelines(); CreateSized();
    if (g_check) return RunCheck();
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
        if (kCaps[g_cap])
        {
            const double step = 1.0 / kCaps[g_cap]; double n = Now();
            due += step; if (due < n - step || due > n + step) due = n;
            while ((n = Now()) < due) { if (due - n > 0.002) Sleep(1); else YieldProcessor(); }
        }
        const double t = Now(); double dt = t - last; last = t; if (dt > 0.25) { dt = 0.25; cut = true; }
        was = w;
        if (!g_paused) { w.t += dt; w.z += dt * kSpeeds[g_speedIdx]; if (g_turn) w.turn += dt; }
        const UINT bi = Begin();
        DrawFrame(bi, w, was, ++frameNo, cut); cut = false;
        Submit();
        g_sc->Present(g_vsync ? 1 : 0, (!g_vsync && g_tearing) ? DXGI_PRESENT_ALLOW_TEARING : 0);
        g_fenceVal[bi] = g_nextFence; g_queue->Signal(g_fence, g_nextFence++);
        frames++; if (t - fpsT >= 0.5) { fps = frames / (t - fpsT); frames = 0; fpsT = t; UpdateTitle(fps); }
    }
    WaitIdle();
    timeEndPeriod(1);
    return 0;
}
