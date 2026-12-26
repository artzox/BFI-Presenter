// Frame warp's Direct3D 12 textures and passes run on a real device without a game: Wine's d3d12 on Mesa's software Vulkan driver.
// The game's side is played here (a HUD texture, motion vectors, depth, a Present); the add-on's own code does the rest. See run.sh.
#include "../../dx/bfi_presenter.cpp"
extern "C" __declspec(dllexport) void ReShadeLogMessage(HMODULE, int, const char *m) { printf("  log: %.230s\n", m); fflush(stdout); }
static int bad = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { bad++; printf("FAILED line %d: %s\n", __LINE__, #c); fflush(stdout); } } while (0)
static const UINT W = 960, H = 540, MW = 556, MH = 314;
static ID3D12Resource *Tex(UINT w, UINT h, DXGI_FORMAT f, bool rt)
{
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd = {}; rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; rd.Width = w; rd.Height = h; rd.DepthOrArraySize = 1; rd.MipLevels = 1; rd.Format = f; rd.SampleDesc.Count = 1;
    rd.Flags = rt ? D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET : D3D12_RESOURCE_FLAG_NONE;
    ID3D12Resource *r = nullptr; CHECK(SUCCEEDED(g_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&r)))); return r;
}
struct Player { ID3D12CommandAllocator *a[8] = {}; ID3D12GraphicsCommandList *l = nullptr; UINT64 f[8] = {}; int k = 0; };
static Player game, pres;
static void Make(Player &p) { for (auto &a : p.a) g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a)); g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, p.a[0], nullptr, IID_PPV_ARGS(&p.l)); p.l->Close(); }
static ID3D12GraphicsCommandList *Open(Player &p, ID3D12Fence *f) { WaitFence(f, p.f[p.k], g_gameFenceEvent); p.a[p.k]->Reset(); p.l->Reset(p.a[p.k], nullptr); return p.l; }
static void Send(Player &p, ID3D12CommandQueue *q, ID3D12Fence *f, UINT64 v) { CHECK(SUCCEEDED(p.l->Close())); ID3D12CommandList *x[] = { p.l }; q->ExecuteCommandLists(1, x); q->Signal(f, v); p.f[p.k] = v; p.k = (p.k + 1) % 8; }
static ID3D12Resource *hudTex, *mv, *dep, *rb; static ID3D12DescriptorHeap *rtvs; static UINT rstep;
static D3D12_CPU_DESCRIPTOR_HANDLE Rtv(int i) { auto h = rtvs->GetCPUDescriptorHandleForHeapStart(); h.ptr += i * rstep; return h; }
static UINT64 shownId = 0; static float layerAt[3] = { -9, -9, -9 }; static int flowMiss = 0, layerMiss = 0, frames = 0; static UINT64 slotsSeen = 0;
static bool lag = false;                                                       // the presenter's reads finish a frame late
static void OneFrame(bool hud, bool dlss = true, bool effects = true)
{
    frames++;
    const float x = (float)(frames * 7 % 900);
    ID3D12GraphicsCommandList *l = Open(game, g_gameFence);
    D3D12_RESOURCE_BARRIER b[4] = { Transition(g_virt[g_cur], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET), Transition(hudTex, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET),
                                    Transition(mv, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET), Transition(dep, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET) };
    l->ResourceBarrier(4, b);
    const float sky[4] = { .2f, .3f, .4f, 1 }, car[4] = { .8f, .1f, .1f, 1 }, bar[4] = { .1f, .9f, .1f, 1 }, none[4] = {}, m[4] = { 7.0f / W, 0, 0, 0 }, z[4] = { .3f, 0, 0, 0 };
    D3D12_RECT rc = { (LONG)x, 200, (LONG)x + 200, 400 }, rh = { 40, 40, 240, 80 };
    l->ClearRenderTargetView(Rtv(g_cur), sky, 0, nullptr); l->ClearRenderTargetView(Rtv(g_cur), car, 1, &rc); if (hud) l->ClearRenderTargetView(Rtv(g_cur), bar, 1, &rh);
    l->ClearRenderTargetView(Rtv(6), none, 0, nullptr); if (hud) l->ClearRenderTargetView(Rtv(6), bar, 1, &rh);
    l->ClearRenderTargetView(Rtv(7), m, 0, nullptr); l->ClearRenderTargetView(Rtv(8), z, 0, nullptr);
    for (auto &t : b) std::swap(t.Transition.StateBefore, t.Transition.StateAfter);
    std::swap(b[1].Transition.StateBefore, b[1].Transition.StateAfter); D3D12_RESOURCE_BARRIER keep[3] = { b[0], b[2], b[3] }; l->ResourceBarrier(3, keep);   // the HUD texture is still a target at its capture
    if (dlss)
    {
        gmo::Res rm = {}, rd = {}; rm.native = mv; rm.state = 0; rd.native = dep; rd.state = 0;
        gmo::Tag tm = {}, td = {}; tm.res = &rm; tm.bufType = 1; td.res = &rd; td.bufType = 0;
        slp::Consts c = {}; c.mvecScale[0] = c.mvecScale[1] = 1; c.mvInvalid = 1e9f; c.depthInverted = 1; c.zNear = .1f; c.zFar = 1000; c.fov = 1; c.aspect = 1.78f;
        const gmo::Tag *tg[2] = { &td, &tm };
        std::lock_guard<std::mutex> k(gmo::lk); gmo::Feed(tg, c, l, 0);
    }
    if (hud) gmo::CaptureUi(l, hudTex, 0);
    D3D12_RESOURCE_BARRIER h = Transition(hudTex, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON); l->ResourceBarrier(1, &h);
    if (effects && pfx::Wanted())                                              // ReShade's effects begin: the frame from before them (pfx::Copy, without a runtime)
    {
        if (!pfx::clean12) pfx::clean12 = Tex(W, H, StageFormat(), false);
        D3D12_RESOURCE_BARRIER p[2] = { Transition(g_virt[g_cur], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE), Transition(pfx::clean12, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST) };
        l->ResourceBarrier(2, p); l->CopyResource(pfx::clean12, g_virt[g_cur]); for (auto &t : p) std::swap(t.Transition.StateBefore, t.Transition.StateAfter); l->ResourceBarrier(2, p); pfx::captured = true;
    }
    Send(game, g_gameQueue, g_gameFence, ++g_gameFenceVal);
    SubmitGameFrameLocked();                                                   // the add-on's side of the game's Present
    // the presenter: the newest frame, with the one before kept, its motion and HUD layer read on its own queue
    const UINT64 done = g_gameFence->GetCompletedValue(); int pick = -1; UINT64 id = 0;
    EnterCriticalSection(&g_lock);
    for (UINT i = 0; i < kStage; i++) if (g_stageId[i] > id && g_stageFence[i] <= done) { pick = (int)i; id = g_stageId[i]; }
    if (pick >= 0 && id != shownId) { g_presPrevSlot = g_presCurSlot; g_presCurSlot = pick; }
    LeaveCriticalSection(&g_lock);
    if (pick < 0 || id == shownId) return;
    slotsSeen |= 1ull << pick;
    static ID3D12DescriptorHeap *vh = nullptr; if (!vh) { D3D12_DESCRIPTOR_HEAP_DESC d = { D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 64, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0 }; g_device->CreateDescriptorHeap(&d, IID_PPV_ARGS(&vh)); }
    const UINT st = g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV); int r = 0;
    ID3D12Resource *fl = gmo::FlowFor(pick, gmo::WriteFlowSrvs(vh->GetCPUDescriptorHandleForHeapStart(), st)), *la = gmo::LayerFor(pick, id, gmo::WriteLayerSrvs(vh->GetCPUDescriptorHandleForHeapStart(), st), &r);
    if (!fl) flowMiss++; if (!la) layerMiss++;
    l = Open(pres, g_presFence);
    if (la)
    {
        D3D12_RESOURCE_BARRIER t = Transition(la, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE); l->ResourceBarrier(1, &t);
        D3D12_TEXTURE_COPY_LOCATION d = {}, s = {}; d.pResource = rb; d.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; const DXGI_FORMAT f = la->GetDesc().Format; const UINT bpp = f == DXGI_FORMAT_R16_FLOAT ? 2 : 8;
        d.PlacedFootprint.Footprint = { f, W, 200, 1, (W * bpp + 255) & ~255u }; s.pResource = la; s.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; D3D12_BOX bx = { 0, 0, 0, W, 200, 1 };
        l->CopyTextureRegion(&d, 0, 0, 0, &s, &bx); std::swap(t.Transition.StateBefore, t.Transition.StateAfter); l->ResourceBarrier(1, &t);
    }
    const UINT64 v = ++g_presFenceVal; g_presQueue->Wait(g_gameFence, g_stageFence[pick]); Send(pres, g_presQueue, g_presFence, v);
    EnterCriticalSection(&g_lock); g_readFence[pick] = v; if (g_presPrevSlot >= 0) g_readFence[g_presPrevSlot] = v; LeaveCriticalSection(&g_lock);
    shownId = id; g_shownGameFrames.store(id);
    if (la && !lag)
    {
        WaitFence(g_presFence, v, g_gameFenceEvent); uint8_t *p = nullptr; D3D12_RANGE none0 = { 0, 0 }; rb->Map(0, nullptr, (void **)&p); const UINT bpp = la->GetDesc().Format == DXGI_FORMAT_R16_FLOAT ? 2 : 8, pitch = (W * bpp + 255) & ~255u;
        auto at = [&](int X, int Y) { uint16_t hv = *(uint16_t *)(p + Y * pitch + X * bpp + (bpp == 8 ? 6 : 0)); return hv == 0x3C00 ? 1.0f : hv == 0 ? 0.0f : -5.0f; };
        layerAt[0] = at(140, 60); layerAt[1] = at(600, 60); layerAt[2] = at(243, 60); rb->Unmap(0, &none0);
    }
}
static void Play(double secs, bool hud = true, bool dlss = true) { const double t = Now(); while (Now() - t < secs) { OneFrame(hud, dlss); Sleep(8); } }
static double MB() { return (double)gmo::Bytes() / 1048576.0; }
static int Pre() { int n = 0; for (auto p : g_pre) n += p != nullptr; return n; }
static void Alive(const char *w) { const HRESULT h = g_device->GetDeviceRemovedReason(); CHECK(h == S_OK); printf("%-52s %6.1f MB, %d slots with textures, layer %.0f %.0f %.0f, device %s\n", w, MB(), Pre(), layerAt[0], layerAt[1], layerAt[2], h == S_OK ? "fine" : "LOST"); fflush(stdout); }
int main()
{
    reshade::internal::get_reshade_module_handle(GetModuleHandleA(nullptr));
    InitializeCriticalSection(&g_cfgLock); InitializeCriticalSection(&g_lock); InitializeCriticalSection(&g_submitLock);
    { LARGE_INTEGER f; QueryPerformanceFrequency(&f); g_qpcFreq = (double)f.QuadPart; }
    char dir[MAX_PATH]; GetCurrentDirectoryA(MAX_PATH, dir); snprintf(g_iniPath, sizeof(g_iniPath), "%s\\none.ini", dir); snprintf(g_logPath, sizeof(g_logPath), "%s\\BFIPresenter_log.csv", dir);
    CHECK(SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&g_device)))); if (!g_device) return 1;
    D3D12_COMMAND_QUEUE_DESC qd = {}; g_device->CreateCommandQueue(&qd, IID_PPV_ARGS(&g_gameQueue)); g_device->CreateCommandQueue(&qd, IID_PPV_ARGS(&g_presQueue));
    g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_gameFence)); g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_presFence)); g_gameFenceEvent = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    g_desc.Width = W; g_desc.Height = H; g_desc.Format = DXGI_FORMAT_R10G10B10A2_UNORM; g_stageFmt = g_desc.Format; g_bufCount = 3;
    for (UINT i = 0; i < 3; i++) g_virt[i] = Tex(W, H, g_desc.Format, true);
    for (UINT i = 0; i < kStage; i++) { g_stage[i] = Tex(W, H, g_desc.Format, false); g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_copyAlloc[i])); }
    g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_copyAlloc[0], nullptr, IID_PPV_ARGS(&g_copyList)); g_copyList->Close();
    hudTex = Tex(W, H, DXGI_FORMAT_R16G16B16A16_FLOAT, true); mv = Tex(MW, MH, DXGI_FORMAT_R16G16_FLOAT, true); dep = Tex(MW, MH, DXGI_FORMAT_R32_FLOAT, true); Make(game); Make(pres);
    { D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_READBACK; D3D12_RESOURCE_DESC rd = {}; rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; rd.Width = 4 << 20; rd.Height = rd.DepthOrArraySize = rd.MipLevels = 1; rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
      g_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rb)); }
    { D3D12_DESCRIPTOR_HEAP_DESC d = { D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 16, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0 }; g_device->CreateDescriptorHeap(&d, IID_PPV_ARGS(&rtvs)); rstep = g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV); }
    for (UINT i = 0; i < 3; i++) g_device->CreateRenderTargetView(g_virt[i], nullptr, Rtv(i)); g_device->CreateRenderTargetView(hudTex, nullptr, Rtv(6)); g_device->CreateRenderTargetView(mv, nullptr, Rtv(7)); g_device->CreateRenderTargetView(dep, nullptr, Rtv(8));
    { HMODULE dc = LoadLibraryA("d3dcompiler_47.dll"); auto f = (PFN_D3DCompile)(void *)GetProcAddress(dc, "D3DCompile"); for (int i : { 0, (int)kShWarpGame, (int)kShWarpHud, (int)kShWarpHudLayer }) CHECK(Compile(f, kShEntry[i], kShTarget[i], &g_shBlob[i])); g_shDone = 1; }
    g_shared.enabled = 1; g_shared.frameWarp = 1; g_shared.warpGame = 1; g_shared.warpInterp = 0; g_shared.hudFromDlss = 0; g_status.warpOn = 2; g_status.managed = 1; g_active = true; g_running = true; g_lastPresentT = 0.0;
    gmo::state = 1;

    while (frames < 30 && Now() < 1e12) Play(1); Alive("at work, the game's HUD texture captured");
    CHECK(gmo::LayerSmall()); CHECK(layerAt[0] == 1 && layerAt[1] == 0 && layerAt[2] == 1); CHECK(flowMiss < 5); const double full = MB(); CHECK(full > 5);
    printf("  slots used %llx, no motion for %d and no layer for %d of %d frames\n", (unsigned long long)slotsSeen, flowMiss, layerMiss, frames);
    lpause::hold = true; g_status.warpOn = 1; Play(2); Alive("waiting for a load"); CHECK(MB() < 0.1); CHECK(lpause::missing.load() > 0.8 * full && lpause::missing.load() < 1.2 * full);
    Play(5); Alive("and what it let go of released"); CHECK(gmo::retired.empty() && gmo::flowRetired.empty());
    lpause::hold = false; g_status.warpOn = 2; flowMiss = 0; layerAt[0] = -9; Play(3); Alive("back"); CHECK(layerAt[0] == 1 && MB() > 0.7 * full); CHECK(flowMiss < 6);
    for (int i = 0; i < 40; i++) { lpause::hold = i & 1; Play(0.15); } lpause::hold = false; Play(1); Alive("on and off 20 times");
    g_shared.frameWarp = 0; Play(12); Alive("switched off for 12 s"); CHECK(MB() < 0.1);
    g_shared.frameWarp = 1; Play(2); Alive("on again"); CHECK(layerAt[0] == 1);
    // another kind of HUD layer (the two copies of the frame before and after its HUD): the full layer, from then on
    { gmo::EnsureLayer(false); Play(2); Alive("the full layer"); CHECK(!gmo::LayerSmall()); CHECK(layerAt[0] == 1 && layerAt[1] == 0); }
    lag = true; Play(3); lag = false; Alive("the presenter's reads a frame late");
    Play(13); Alive("13 s on: idle slots given back"); int used = 0; for (auto t : g_slotUsed) used += Now() - t < 10.0; printf("  %d slots gone round, %d with textures\n", used, Pre()); CHECK(Pre() <= used);
    ReleaseFrameResources(); CHECK(g_device->GetDeviceRemovedReason() == S_OK);
    printf("%d checks, %d failed\n", checks, bad); fflush(stdout); TerminateProcess(GetCurrentProcess(), bad); return 0;
}
