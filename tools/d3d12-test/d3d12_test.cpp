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
static ID3D12Resource *lensPre = nullptr, *lensFin = nullptr; static int layerRun[2] = { -1, -1 };   // a lens among the effects: the frame before and after it; the HUD layer in row 60
static bool find = false; static int hudIn = 0, hudOf = 0, hudWrong = 0, hudAll = 0;      // a HUD drawn into the frame and never captured (t54): what the motion says is HUD
static bool weapon = false; static int wx = 400, wd = 3; static int rideIn = 0, rideOf = 0, cntIn = 0, cntOf = 0, rideWrong = 0; static float cntHeld = -9; static long rideSum = 0, rideOfSum = 0; static int rideHist[11] = {}, uiFrames = 0, uiOff = 0, uiGone = 0, uiHeld = 0, turned = 0;   // t88: a weapon that sways, a hologram beside it, and a counter in the HUD texture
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
    l->ClearRenderTargetView(Rtv(g_cur), sky, 0, nullptr); l->ClearRenderTargetView(Rtv(g_cur), car, 1, &rc); if (hud || find) l->ClearRenderTargetView(Rtv(g_cur), bar, 1, &rh);
    if (find)                                                                   // stripes moving 7 px to the left a frame, and strokes like letters standing still: solid ones, and some half see-through
    {
        auto stripes = [&](int x0, int x1, int y0, int y1, float a)
        {
            for (int i = 0, X = -(frames * 7 % 2310); X < x1; i++)
            {
                const int w = 11 + (i % 210) * 37 % 23; const float c = (float)((i % 210) * 53 % 97) / 97.f, col[4] = { c * (1 - a) + .95f * a, (1 - c) * (1 - a) + .95f * a, .3f * (1 - a) + .95f * a, 1 };
                D3D12_RECT q = { std::max(X, x0), y0, std::min(X + w, x1), y1 }; if (q.right > q.left) l->ClearRenderTargetView(Rtv(g_cur), col, 1, &q); X += w;
            }
        };
        stripes(0, W, 0, H, 0);
        const float white[4] = { .95f, .95f, .95f, 1 };
        for (int k = 0, X = 44; X < 234; k++) { D3D12_RECT q = { X, 40, X + 3 + k % 3, 80 }; l->ClearRenderTargetView(Rtv(g_cur), white, 1, &q); X += 9 + k * 5 % 7; }
        for (int k = 0, X = 604; X < 794; k++) { stripes(X, X + 3 + k % 3, 440, 480, .6f); X += 9 + k * 5 % 7; }
    }
    l->ClearRenderTargetView(Rtv(6), none, 0, nullptr); if (hud) l->ClearRenderTargetView(Rtv(6), bar, 1, &rh);
    l->ClearRenderTargetView(Rtv(7), m, 0, nullptr); l->ClearRenderTargetView(Rtv(8), z, 0, nullptr);
    if (weapon)
    {
        const int was = wd; if (wx > 460) wd = -3; if (wx < 340) wd = 3; wx += wd; turned = was != wd ? 0 : turned + 1;
        const float body[4] = { .05f, .06f, .07f, 1 }, lit[4] = { .1f, .9f, .8f, 1 }, wm[4] = { -(float)wd / W, 0, 0, 0 }, wz[4] = { .6f, 0, 0, 0 };
        const D3D12_RECT g = { wx, 160, wx + 300, 192 };
        l->ClearRenderTargetView(Rtv(g_cur), body, 1, &g); const D3D12_RECT gm = { g.left * (LONG)MW / (LONG)W, g.top * (LONG)MH / (LONG)H, g.right * (LONG)MW / (LONG)W, g.bottom * (LONG)MH / (LONG)H }, gd = gm; l->ClearRenderTargetView(Rtv(7), wm, 1, &gm); l->ClearRenderTargetView(Rtv(8), wz, 1, &gd);
        for (int k = 0; k < 10; k++) { const D3D12_RECT q = { wx + 200 + k * 9, 148, wx + 204 + k * 9, 158 }; l->ClearRenderTargetView(Rtv(g_cur), lit, 1, &q); }
        const D3D12_RECT q = { wx + 20, 148, wx + 80, 158 }; l->ClearRenderTargetView(Rtv(g_cur), lit, 1, &q); if (hud) l->ClearRenderTargetView(Rtv(6), lit, 1, &q);
    }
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
    auto whole = [&](ID3D12Resource *from)
    {
        D3D12_RESOURCE_BARRIER p[2] = { Transition(from, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE), Transition(g_virt[g_cur], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST) };
        l->ResourceBarrier(2, p); l->CopyResource(g_virt[g_cur], from); for (auto &t : p) std::swap(t.Transition.StateBefore, t.Transition.StateAfter); l->ResourceBarrier(2, p);
    };
    if (lensPre) whole(lensPre);
    if (effects && pfx::Wanted())                                              // ReShade's effects begin: the frame from before them (pfx::Copy, without a runtime)
    {
        if (!pfx::clean12) pfx::clean12 = Tex(W, H, StageFormat(), false);
        D3D12_RESOURCE_BARRIER p[2] = { Transition(g_virt[g_cur], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE), Transition(pfx::clean12, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST) };
        l->ResourceBarrier(2, p); l->CopyResource(pfx::clean12, g_virt[g_cur]); for (auto &t : p) std::swap(t.Transition.StateBefore, t.Transition.StateAfter); l->ResourceBarrier(2, p); pfx::captured = true;
    }
    if (lensPre) whole(lensFin);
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
    if (find && fl)
    {
        D3D12_RESOURCE_BARRIER q = Transition(fl, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE); l->ResourceBarrier(1, &q);
        D3D12_TEXTURE_COPY_LOCATION d = {}, s = {}; d.pResource = rb; d.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; d.PlacedFootprint.Offset = 2 << 20; const D3D12_RESOURCE_DESC fd = fl->GetDesc();
        d.PlacedFootprint.Footprint = { fd.Format, (UINT)fd.Width, fd.Height, 1, ((UINT)fd.Width * 8 + 255) & ~255u }; s.pResource = fl; s.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        l->CopyTextureRegion(&d, 0, 0, 0, &s, nullptr); std::swap(q.Transition.StateBefore, q.Transition.StateAfter); l->ResourceBarrier(1, &q);
    }
    const UINT64 v = ++g_presFenceVal; g_presQueue->Wait(g_gameFence, g_stageFence[pick]); Send(pres, g_presQueue, g_presFence, v);
    EnterCriticalSection(&g_lock); g_readFence[pick] = v; if (g_presPrevSlot >= 0) g_readFence[g_presPrevSlot] = v; LeaveCriticalSection(&g_lock);
    shownId = id; g_shownGameFrames.store(id);
    if (find && fl)
    {
        WaitFence(g_presFence, v, g_gameFenceEvent); uint8_t *p = nullptr; rb->Map(0, nullptr, (void **)&p); p += 2 << 20; const D3D12_RESOURCE_DESC fd = fl->GetDesc(); const UINT pitch = ((UINT)fd.Width * 8 + 255) & ~255u;
        hudIn = hudOf = hudWrong = hudAll = 0; rideIn = rideOf = cntIn = cntOf = rideWrong = 0;
        if (weapon)
            for (UINT Y = 0; Y < fd.Height; Y++) for (UINT X = 0; X < fd.Width; X++)
            {
                const float fx = (X + .5f) * W / fd.Width, fy = (Y + .5f) * H / fd.Height; const float mx = gmo::HalfF(*(uint16_t *)(p + Y * pitch + X * 8)) * W; const bool with = fabsf(mx - (float)wd) < 0.6f;
                const int k = (int)(fx - wx - 200) / 9; const bool stroke = fx > wx + 200 && k < 10 && fx - wx - 200 - k * 9 < 4;
                if (fy > 149 && fy < 157 && stroke) { rideOf++; rideIn += with; } else if (fy > 149 && fy < 157 && fx > wx + 21 && fx < wx + 79) { cntOf++; cntIn += with; }
                else if (fy < 130 || fy > 220 || fx < wx - 30 || fx > wx + 330) rideWrong += with;
            }
        if (weapon && turned > 1) { if (gmo::stillhud::rodeUi) { uiFrames++; uiOff += cntIn < 0.95 * cntOf; uiHeld += cntHeld != 0.0f; } else uiGone++; rideSum += rideIn; rideOfSum += rideOf; rideHist[10 * rideIn / std::max(1, rideOf)]++; }
        for (UINT Y = 0; Y < fd.Height; Y++) for (UINT X = 0; X < fd.Width; X++)
        {
            const float fx = (X + .5f) * W / fd.Width, fy = (Y + .5f) * H / fd.Height; const bool is = *(uint16_t *)(p + Y * pitch + X * 8 + 6) == 0xC000;      // w = -2
            auto in = [&](int x0, int y0, int x1, int y1, int g) { return fx > x0 - g && fx < x1 + g && fy > y0 - g && fy < y1 + g; };
            if (in(40, 40, 240, 80, 0) || in(600, 440, 800, 480, 0)) { hudOf++; hudIn += is; } else if (!in(40, 40, 240, 80, gmo::lens12::Tex() ? 16 : 6) && !in(600, 440, 800, 480, gmo::lens12::Tex() ? 16 : 6)) { hudAll++; hudWrong += is; }
        }
        D3D12_RANGE none0 = { 0, 0 }; rb->Unmap(0, &none0);
    }
    if (la && !lag)
    {
        WaitFence(g_presFence, v, g_gameFenceEvent); uint8_t *p = nullptr; D3D12_RANGE none0 = { 0, 0 }; rb->Map(0, nullptr, (void **)&p); const UINT bpp = la->GetDesc().Format == DXGI_FORMAT_R16_FLOAT ? 2 : 8, pitch = (W * bpp + 255) & ~255u;
        auto at = [&](int X, int Y) { uint16_t hv = *(uint16_t *)(p + Y * pitch + X * bpp + (bpp == 8 ? 6 : 0)); return hv == 0x3C00 ? 1.0f : hv == 0 ? 0.0f : -5.0f; };
        layerAt[0] = at(140, 60); layerAt[1] = at(600, 60); layerAt[2] = at(243, 60); if (weapon) cntHeld = at(wx + 50, 153); layerRun[0] = layerRun[1] = -1; for (int X = 0; X < (int)W; X++) if (at(X, 60) == 1.0f) { if (layerRun[0] < 0) layerRun[0] = X; layerRun[1] = X; } rb->Unmap(0, &none0);
    }
}
// 1.0.80 t20: the HUD capture where the next frame is drawn before this one's copies are read (frame generation's plugin presents): both copies read
// for frame N have to be N's, whatever has been captured since. The reading queue is held back, so that every copy after it is long made.
static void Pairs()
{
    ID3D12CommandQueue *q = nullptr; D3D12_COMMAND_QUEUE_DESC qd = {}; g_device->CreateCommandQueue(&qd, IID_PPV_ARGS(&q));
    ID3D12Fence *hold = nullptr; g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&hold));
    ID3D12Resource *t = Tex(W, H, g_desc.Format, true); g_device->CreateRenderTargetView(t, nullptr, Rtv(6));
    { std::lock_guard<std::mutex> k(gmo::lk); gmo::CapPairsGo(false); if (gmo::hudCopy) gmo::retired.push_back({ gmo::hudCopy, Now() }); if (gmo::hudFinal) gmo::retired.push_back({ gmo::hudFinal, Now() }); gmo::hudCopy = gmo::hudFinal = nullptr; }
    gmo::hudTagT = -10.0; gmo::capOther = true; Player wr, rd; Make(wr); Make(rd); int wrong = 0, none = 0, n = 0; double mb = 0;
    const uint64_t s0 = gmo::seq;
    for (int i = 1; i <= 40; i++)
    {
        gmo::seq = s0 + i; ID3D12GraphicsCommandList *l = Open(wr, g_presFence);
        D3D12_RESOURCE_BARRIER b = Transition(t, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET); l->ResourceBarrier(1, &b);
        const float c0[4] = { (i % 5) / 5.0f, 0, 0, 1 }, c1[4] = { (i % 5) / 5.0f, 1, 0, 1 };
        l->ClearRenderTargetView(Rtv(6), c0, 0, nullptr); CHECK(gmo::CaptureHudLess(l, t)); l->ClearRenderTargetView(Rtv(6), c1, 0, nullptr); CHECK(gmo::CaptureHudFinal(l, t));
        if (i % 3 == 0) CHECK(gmo::CaptureHudFinal(l, t));                       // copied again after more of its HUD
        std::swap(b.Transition.StateBefore, b.Transition.StateAfter); l->ResourceBarrier(1, &b); Send(wr, g_presQueue, g_presFence, ++g_presFenceVal);
        if (i < 2 || i % 7 == 0) continue;                                       // (a frame never shown now and then)
        // frame i - 1 is shown only now
        l = Open(rd, g_gameFence); ID3D12Resource *pb = nullptr, *pa = nullptr; bool ok; { std::lock_guard<std::mutex> k(gmo::lk); ok = gmo::CapFor(s0 + i - 1, g_gameFenceVal + 1, pb, pa); }
        n++; if (!ok) { none++; Send(rd, q, g_gameFence, ++g_gameFenceVal); continue; }
        D3D12_RESOURCE_BARRIER rr[2] = { Transition(pb, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE), Transition(pa, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE) }; l->ResourceBarrier(2, rr);
        for (int k = 0; k < 2; k++) { D3D12_TEXTURE_COPY_LOCATION d = {}, s = {}; d.pResource = rb; d.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; d.PlacedFootprint.Offset = k * 65536; d.PlacedFootprint.Footprint = { g_desc.Format, 16, 4, 1, 256 };
            s.pResource = k ? pa : pb; s.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; D3D12_BOX bx = { 0, 0, 0, 16, 4, 1 }; l->CopyTextureRegion(&d, 0, 0, 0, &s, &bx); }
        for (auto &x : rr) std::swap(x.Transition.StateBefore, x.Transition.StateAfter); l->ResourceBarrier(2, rr);
        q->Wait(hold, i); Send(rd, q, g_gameFence, ++g_gameFenceVal);
        // the game goes on drawing the next frame meanwhile (as far as it gets without a Present)
        gmo::seq = s0 + i + 1; ID3D12GraphicsCommandList *m = Open(wr, g_presFence); std::swap(b.Transition.StateBefore, b.Transition.StateAfter); m->ResourceBarrier(1, &b);
        const float c2[4] = { ((i + 1) % 5) / 5.0f, 0, 0, 1 }; m->ClearRenderTargetView(Rtv(6), c2, 0, nullptr); CHECK(gmo::CaptureHudLess(m, t)); CHECK(gmo::CaptureHudFinal(m, t));
        std::swap(b.Transition.StateBefore, b.Transition.StateAfter); m->ResourceBarrier(1, &b); Send(wr, g_presQueue, g_presFence, ++g_presFenceVal); WaitFence(g_presFence, g_presFenceVal, g_gameFenceEvent);
        hold->Signal(i); WaitFence(g_gameFence, g_gameFenceVal, g_gameFenceEvent);
        uint8_t *p = nullptr; rb->Map(0, nullptr, (void **)&p); uint32_t v[2]; memcpy(&v[0], p, 4); memcpy(&v[1], p + 65536, 4); rb->Unmap(0, nullptr);
        const bool ten = g_desc.Format == DXGI_FORMAT_R10G10B10A2_UNORM; const float mx = ten ? 1023.0f : 255.0f; const uint32_t mk = ten ? 1023u : 255u; const int gs = ten ? 10 : 8; const float want = ((i - 1) % 5) / 5.0f;
        if (std::fabs((v[0] & mk) / mx - want) > .01f || std::fabs((v[1] & mk) / mx - want) > .01f || ((v[0] >> gs) & mk) != 0 || ((v[1] >> gs) & mk) != mk) { if (!wrong++) printf("  frame %d: %08x %08x\n", i, v[0], v[1]); }
        mb = std::max(mb, gmo::CapPairsMB() / (W * H * 8.0 / 1048576.0));
    }
    printf("HUD copies read late: %d frames, %d without their own, %d with another frame's, %.0f pairs at most\n", n, none, wrong, mb); fflush(stdout);
    CHECK(wrong == 0); CHECK(none <= 1); CHECK(mb <= 4.01); CHECK(g_device->GetDeviceRemovedReason() == S_OK);
    gmo::capOther = false; { std::lock_guard<std::mutex> k(gmo::lk); gmo::CapPairsGo(false); } gmo::hudCopyT = -10.0; g_device->CreateRenderTargetView(hudTex, nullptr, Rtv(6));
}
// 1.1.0 t77: a HUD texture drawn into and left several times a frame (Control Resonant) is copied from the fewest times lately on, by the
// capture's own event handlers; what is captured has to be the whole frame's HUD whatever the number of times.
static ID3D12GraphicsCommandList *evList = nullptr;
static void Times()
{
    static uint64_t (*vt[8])(void *); for (auto &f : vt) f = [](void *) -> uint64_t { return 0x1234; }; vt[0] = [](void *) -> uint64_t { return (uint64_t)evList; };
    struct { void *v; } fake = { vt }; auto *cl = (reshade::api::command_list *)&fake; auto *dev0 = g_gameRsDev.load(); g_gameRsDev = (reshade::api::device *)0x1234;
    const auto s0 = g_shared; g_shared.hudAuto = 0; g_shared.hudCapture = 1; g_shared.hudCaptureFloat = 1; hc::enabled = true; hc::drawnFrames = 400; const int f0 = (int)hc::drawnFrames; (void)f0;
    hp::on_init_view(nullptr, { (uint64_t)hudTex }, reshade::api::resource_usage::render_target, {}, { 0x777 });
    Player wr; Make(wr); int wrong = 0, kept = 0; uint32_t few = 0, many = 0;
    for (int i = 0; i < 70; i++)
    {
        const int n = i == 30 ? 4 : i >= 50 ? 5 + i % 4 : 6; const bool other = i >= 40 && i < 50;
        const float c = (float)(1 + i % 7) / 8; evList = Open(wr, g_presFence); hc::secUi = 0; gmo::uiCapFresh = false;
        D3D12_RESOURCE_BARRIER b = Transition(hudTex, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET); evList->ResourceBarrier(1, &b); const float none[4] = {}; evList->ClearRenderTargetView(Rtv(6), none, 0, nullptr);
        auto draw = [&] { for (int k = 0; k < n; k++)
        {
            const reshade::api::resource_view v = { 0x777 }; hc::on_bind_rt(cl, 1, &v, {}); hc::on_draw_idx(cl, 6, 1, 0, 0, 0);
            const float col[4] = { c, 0, 0, 1 }; const D3D12_RECT r = { k * 16, 0, k * 16 + 16, 4 }; evList->ClearRenderTargetView(Rtv(6), col, 1, &r);
            const reshade::api::resource rs = { (uint64_t)hudTex }; const reshade::api::resource_usage from = reshade::api::resource_usage::render_target, to = reshade::api::resource_usage::shader_resource; hc::on_barrier(cl, 1, &rs, &from, &to);
        } };
        if (other) { std::thread t(draw); t.join(); } else draw();
        std::swap(b.Transition.StateBefore, b.Transition.StateAfter); evList->ResourceBarrier(1, &b); const uint32_t copies = hc::secUi.load();
        hc::AtPresent(); CHECK(gmo::uiCapFresh.load());
        CHECK(gmo::uiCap[0] != nullptr); if (!gmo::uiCap[0]) break;
        D3D12_RESOURCE_BARRIER q = Transition(gmo::uiCap[0], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE); evList->ResourceBarrier(1, &q);
        D3D12_TEXTURE_COPY_LOCATION d = {}, sl = {}; d.pResource = rb; d.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; d.PlacedFootprint.Footprint = { DXGI_FORMAT_R16G16B16A16_FLOAT, 160, 4, 1, 1280 }; sl.pResource = gmo::uiCap[0]; sl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        const D3D12_BOX bx = { 0, 0, 0, 160, 4, 1 }; evList->CopyTextureRegion(&d, 0, 0, 0, &sl, &bx); std::swap(q.Transition.StateBefore, q.Transition.StateAfter); evList->ResourceBarrier(1, &q);
        Send(wr, g_presQueue, g_presFence, ++g_presFenceVal); WaitFence(g_presFence, g_presFenceVal, g_gameFenceEvent);
        uint8_t *p = nullptr; rb->Map(0, nullptr, (void **)&p); int good = 0; for (int k = 0; k < 9; k++) { const float h = gmo::HalfF(((uint16_t *)p)[(k * 16 + 8) * 4]); good += std::fabs(h - (k < n ? c : 0.0f)) < 0.002f; } rb->Unmap(0, nullptr);
        if (i == 30) { kept = copies == 0; } else if (good != 9) { if (!wrong++) printf("  frame %d: %d of 9 as drawn, %u copies of %d\n", i, good, copies, n); }
        if (i >= 17 && i < 30) few = std::max(few, copies); if (other) many = std::max(many, copies);
    }
    printf("a HUD texture left 6 times a frame: %u copies, %u from another thread, %d frames wrong\n", few, many, wrong); fflush(stdout);
    CHECK(wrong == 0); CHECK(few == 1); CHECK(many == 6); CHECK(kept == 1); CHECK(hc::secUiLater.load() > 100 && hc::secUiKept.load() >= 1); CHECK(g_device->GetDeviceRemovedReason() == S_OK);
    hc::enabled = false; g_shared = s0; g_gameRsDev = dev0; hc::uiCand[0] = nullptr; hc::uiCopied[0] = nullptr; hc::uiLast[0] = nullptr;
}
static void PlayN(int n) { while (n-- > 0) { OneFrame(true, true); Sleep(8); } }
static void Play(double secs, bool hud = true, bool dlss = true) { const double t = Now(); while (Now() - t < secs) { OneFrame(hud, dlss); Sleep(8); } }
// 1.0.80 t47: a lens among ReShade's effects: found, and the HUD layer and the slot's frame from before the effects bent as the finished picture is
static void Lens()
{
    const bool ten = g_desc.Format == DXGI_FORMAT_R10G10B10A2_UNORM; std::vector<uint32_t> a(W * H), z(W * H);
    auto col = [&](uint32_t r, uint32_t g, uint32_t b) { return ten ? (r << 2) | (g << 12) | (b << 22) | (3u << 30) : r | (g << 8) | (b << 16) | 0xFF000000u; };
    uint32_t q = 7; auto rnd = [&](uint32_t n) { q = q * 1664525u + 1013904223u; return (q >> 8) % n; };
    for (auto &v : a) v = col(60, 80, 100);
    for (int n = 0; n < 2500; n++) { const uint32_t x = rnd(W), y = rnd(H), w = 3 + rnd(40), h = 3 + rnd(40), v = rnd(200), c = col(v, 200 - v, rnd(200)); for (uint32_t j = y; j < std::min(H, y + h); j++) for (uint32_t i = x; i < std::min(W, x + w); i++) a[j * W + i] = c; }
    const uint32_t bar = col(26, 230, 26); for (UINT j = 40; j < 80; j++) for (UINT i = 40; i < 240; i++) a[j * W + i] = bar;
    int l0 = -1, l1 = -1;
    for (UINT j = 0; j < H; j++) for (UINT i = 0; i < W; i++)
    {
        const double x = (i + .5) / W * 2 - 1, y = (j + .5) / H * 2 - 1, k = -0.03 * (x * x * 3.16 + y * y) / 4.16;
        const int X = std::min((int)W - 1, std::max(0, (int)std::floor(i + .5 + 480 * x * k))), Y = std::min((int)H - 1, std::max(0, (int)std::floor(j + .5 + 270 * y * k)));
        z[j * W + i] = a[Y * W + X]; if (j == 60 && z[j * W + i] == bar) { if (l0 < 0) l0 = (int)i; l1 = (int)i; }
    }
    auto put = [&](const std::vector<uint32_t> &v)
    {
        ID3D12Resource *t = Tex(W, H, g_desc.Format, false), *u = gmo::lens12::Buf(D3D12_HEAP_TYPE_UPLOAD, 3840 * H); uint8_t *p = nullptr; u->Map(0, nullptr, (void **)&p); for (UINT y = 0; y < H; y++) memcpy(p + y * 3840, &v[y * W], W * 4); u->Unmap(0, nullptr);
        ID3D12GraphicsCommandList *l = Open(game, g_gameFence); D3D12_RESOURCE_BARRIER b = Transition(t, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST); l->ResourceBarrier(1, &b);
        D3D12_TEXTURE_COPY_LOCATION d = {}, s = {}; d.pResource = t; d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; s.pResource = u; s.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; s.PlacedFootprint.Footprint = { g_desc.Format, W, H, 1, 3840 }; l->CopyTextureRegion(&d, 0, 0, 0, &s, nullptr);
        std::swap(b.Transition.StateBefore, b.Transition.StateAfter); l->ResourceBarrier(1, &b); Send(game, g_gameQueue, g_gameFence, ++g_gameFenceVal); WaitFence(g_gameFence, g_gameFenceVal, g_gameFenceEvent); u->Release(); return t;
    };
    g_shared.hudLens = 1; lensPre = put(a); lensFin = put(z); const double t0 = Now();
    while (Now() - t0 < 60 && !(gmo::lens12::Tex() && gmo::lens12::w.looks >= 6)) Play(0.3);   // (six frames compared: the map settles)
    const bool found = gmo::lens12::Tex() != nullptr; layerRun[0] = layerRun[1] = -1; gmo::uiSparse = true;   // (software drawing: a frame takes longer than a HUD texture counts as new)
    const int m0 = layerMiss, f0 = frames; Play(3.0); printf("  %d frames, %d without a layer\n", frames - f0, layerMiss - m0);
    printf("a lens: %s after %.1f s, up to %.1f px; the HUD at %d-%d, its layer at %d-%d (before the lens 40-239)\n", found ? "found" : "not found", Now() - t0 - 3, gmo::lens12::w.one[0].map.most, l0, l1, layerRun[0], layerRun[1]);
    CHECK(found); CHECK(std::abs(layerRun[0] - l0) <= 5 && layerRun[0] <= l0 + 1 && std::abs(layerRun[1] - l1) <= 5 && layerRun[1] >= l1 - 1);   // (up to 4 px around the HUD are held with it)
    // the frame before the effects in the newest slot against the finished picture
    WaitFence(g_gameFence, g_gameFenceVal, g_gameFenceEvent); int sl = -1; UINT64 id = 0; for (UINT i = 0; i < kStage; i++) if (g_stageId[i] > id && g_preOk[i]) { sl = (int)i; id = g_stageId[i]; }
    CHECK(sl >= 0);
    if (sl >= 0)
    {
        ID3D12Resource *k = gmo::lens12::Buf(D3D12_HEAP_TYPE_READBACK, 3840 * H); ID3D12GraphicsCommandList *l = Open(game, g_gameFence); D3D12_RESOURCE_BARRIER b = Transition(g_pre[sl], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE); l->ResourceBarrier(1, &b);
        D3D12_TEXTURE_COPY_LOCATION d = {}, s = {}; s.pResource = g_pre[sl]; s.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; d.pResource = k; d.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; d.PlacedFootprint.Footprint = { StageFormat(), W, H, 1, 3840 }; l->CopyTextureRegion(&d, 0, 0, 0, &s, nullptr);
        std::swap(b.Transition.StateBefore, b.Transition.StateAfter); l->ResourceBarrier(1, &b); Send(game, g_gameQueue, g_gameFence, ++g_gameFenceVal); WaitFence(g_gameFence, g_gameFenceVal, g_gameFenceEvent);
        uint8_t *p = nullptr; k->Map(0, nullptr, (void **)&p); const int sh = ten ? 10 : 8, mk = ten ? 1023 : 255; double e0 = 0, e1 = 0;
        for (UINT y = 0; y < H; y++) for (UINT x = 0; x < W; x++) { const uint32_t v = ((uint32_t *)(p + y * 3840))[x]; const int f = (z[y * W + x] >> sh) & mk; e1 += std::abs((int)((v >> sh) & mk) - f); e0 += std::abs((int)((a[y * W + x] >> sh) & mk) - f); }
        printf("  the frame from before the effects against the finished one: %.2f of 255, not bent %.2f\n", e1 / (W * H) * 255 / mk, e0 / (W * H) * 255 / mk); CHECK(e1 < e0 * 0.35); k->Release();
    }
    lensPre->Release(); lensFin->Release(); lensPre = lensFin = nullptr; gmo::uiSparse = false; CHECK(g_device->GetDeviceRemovedReason() == S_OK);
}
// 1.0.80 t23: the camera's step written for each frame while the timing log runs (7 pixels to the left here), and nothing left when it stops.
static void MotionLog()
{
    strcpy(g_logPath, "BFIPresenter_log.csv"); g_logOn = true; Play(9.0); g_logOn = false; Play(6.0);
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA("BFIPresenter_motion_*.csv", &fd); CHECK(h != INVALID_HANDLE_VALUE); if (h == INVALID_HANDLE_VALUE) return; FindClose(h);
    FILE *f = fopen(fd.cFileName, "r"); char l[256]; int n = 0, wrong = 0, noId = 0; if (fgets(l, sizeof l, f)) {} while (fgets(l, sizeof l, f)) { double t, x, y, ex, ey; unsigned long long id; if (sscanf(l, "%lf,%llu,%lf,%lf,%lf,%lf", &t, &id, &x, &y, &ex, &ey) != 6) { wrong++; continue; }
        n++; if (!id) noId++; if (fabs(x + 7) > .05 || fabs(y) > .05 || fabs(ex + 7) > .05 || fabs(ey) > .05) { if (!wrong++) printf("  %s", l); } } fclose(f); DeleteFileA(fd.cFileName);
    printf("motion log: %d frames, %d with another step, %d without a number\n", n, wrong, noId); CHECK(n > 20); CHECK(wrong == 0); CHECK(noId == 0); int left = 0; for (auto &q : gmo::mlog::sl) left += q.rb != nullptr; CHECK(left == 0); CHECK(g_device->GetDeviceRemovedReason() == S_OK);
}
static double MB() { return (double)gmo::Bytes() / 1048576.0; }
static int Pre() { int n = 0; for (auto p : g_pre) n += p != nullptr; return n; }
static void Alive(const char *w) { const HRESULT h = g_device->GetDeviceRemovedReason(); CHECK(h == S_OK); printf("%-52s %6.1f MB, %d slots with textures, layer %.0f %.0f %.0f, device %s\n", w, MB(), Pre(), layerAt[0], layerAt[1], layerAt[2], h == S_OK ? "fine" : "LOST"); fflush(stdout); }
// 1.0.80 t18: a flash drawn between two frames by the presenter's own root signature, search pass and picture shader. A bar that moved 40 pixels has
// to stand halfway; again in the same moment the search isn't made anew; and with other motion sizes its texture is.
static void Between(PFN_D3DCompile comp)
{
    ID3DBlob *pick = nullptr, *tidy = nullptr, *soft = nullptr, *nearB = nullptr, *pic = nullptr; const double t0 = Now();
    CHECK(Compile(comp, "PSIpPick", "ps_5_0", &pick)); CHECK(Compile(comp, "PSIpClean", "ps_5_0", &tidy)); CHECK(Compile(comp, "PSIpSoft", "ps_5_0", &soft)); CHECK(Compile(comp, "PSIpNear", "ps_5_0", &nearB)); printf("  the search compiled in %.0f s\n", Now() - t0); fflush(stdout); const double t1 = Now();
    CHECK(Compile(comp, "PSMain", "ps_5_0", &pic)); printf("  the picture's shader in %.0f s\n", Now() - t1); fflush(stdout);
    ID3D12RootSignature *rs = nullptr; CHECK(MakeRootSig(g_device, &rs, false)); IpPick ip; CHECK(ip.Init(g_device, rs, g_shBlob[0], pick, tidy, soft, nearB)); if (!ip.Ok()) return;
    ID3D12PipelineState *pso = nullptr; D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {}; pd.pRootSignature = rs; pd.VS = { g_shBlob[0]->GetBufferPointer(), g_shBlob[0]->GetBufferSize() }; pd.PS = { pic->GetBufferPointer(), pic->GetBufferSize() };
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = 15; pd.SampleMask = UINT_MAX; pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE; pd.RasterizerState.DepthClipEnable = TRUE;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; pd.NumRenderTargets = 1; pd.RTVFormats[0] = DXGI_FORMAT_R10G10B10A2_UNORM; pd.SampleDesc.Count = 1; CHECK(SUCCEEDED(g_device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso))));
    // 0 newer, 1 older, 2 newer's motion, 3 older's motion, 4 the target; 5 the search's answer; the HUD layer 6
    ID3D12Resource *tx[7] = {}; ID3D12DescriptorHeap *rh = nullptr, *vh = nullptr; D3D12_DESCRIPTOR_HEAP_DESC d = { D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 8, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0 }; g_device->CreateDescriptorHeap(&d, IID_PPV_ARGS(&rh));
    d = { D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 16, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0 }; g_device->CreateDescriptorHeap(&d, IID_PPV_ARGS(&vh)); const UINT vs = g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto R = [&](int i) { auto h = rh->GetCPUDescriptorHandleForHeapStart(); h.ptr += i * rstep; return h; }; auto V = [&](int i) { auto h = vh->GetCPUDescriptorHandleForHeapStart(); h.ptr += i * vs; return h; }; auto G = [&](int i) { auto h = vh->GetGPUDescriptorHandleForHeapStart(); h.ptr += i * vs; return h; };
    D3D12_RESOURCE_BARRIER b[6];
    for (int run = 0; run < 3; run++)
    {
        const UINT mw = run == 2 ? 480 : 556, mh = run == 2 ? 270 : 314;
        ID3D12GraphicsCommandList *l = Open(pres, g_presFence);
        if (run != 1)
        {
            for (int i = 0; i < 7; i++) if (i != 5 && !(run == 2 && (i < 2 || i == 4 || i == 6))) { tx[i] = Tex(i == 2 || i == 3 ? mw : W, i == 2 || i == 3 ? mh : H, i == 2 || i == 3 ? DXGI_FORMAT_R16G16B16A16_FLOAT : i == 6 ? DXGI_FORMAT_R16_FLOAT : DXGI_FORMAT_R10G10B10A2_UNORM, true); g_device->CreateRenderTargetView(tx[i], nullptr, R(i)); g_device->CreateShaderResourceView(tx[i], nullptr, V(i)); }
            const float sky[4] = { .2f, .3f, .4f, 1 }, car[4] = { .8f, .1f, .1f, 1 }, m[4] = { 40.0f / W, 0, 1, .3f }, one[4] = { 1, 1, 1, 1 }, none[4] = {}; const D3D12_RECT rn = { 440, 100, 640, 400 }, ro = { 400, 100, 600, 400 }, hud = { 500, 20, 560, 60 };
            for (int i : { 0, 1, 2, 3, 6 }) { b[0] = Transition(tx[i], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET); if (run == 2 && (i < 2 || i == 6)) continue; l->ResourceBarrier(1, b); l->ClearRenderTargetView(R(i), i < 2 ? sky : i == 6 ? none : m, 0, nullptr);
                if (i < 2) l->ClearRenderTargetView(R(i), car, 1, i ? &ro : &rn); if (i == 6) l->ClearRenderTargetView(R(i), one, 1, &hud); b[0] = Transition(tx[i], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON); l->ResourceBarrier(1, b); }
        }
        Constants c; memset(&c, 0, sizeof(c)); c.frames = 2; c.method = 2; c.gain = .5f; c.knee = .75f; c.ceilLin = 1; c.srcPerOutX = c.srcPerOutY = 1; c.warp = -.5f; c.warpPrevN = 1; c.warpSrc = 1; c.warpZoom = 1; c.warpFixMode = 256 + 128; c.flags = 8192u | 262144u | 2097152u;
        for (int i : { 0, 1, 2, 3 }) b[i] = Transition(tx[i], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); b[4] = Transition(tx[6], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); b[5] = Transition(tx[4], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET); l->ResourceBarrier(6, b);
        l->SetDescriptorHeaps(1, &vh); l->SetGraphicsRootSignature(rs); l->SetGraphicsRoot32BitConstants(0, sizeof(c) / 4, &c, 0);
        for (int i = 1; i < 14; i++) if (i != 9 && i != 8 && i != 10 && i != 13) l->SetGraphicsRootDescriptorTable(i, G(i == 5 || i == 7 ? 1 : i == 4 ? 2 : i == 11 ? 3 : i == 12 ? 6 : 0));
        const UINT64 v = ++g_presFenceVal; CHECK(ip.Size(g_device, tx[2], W, H, V(10), vs, [&](UINT64 f) { WaitFence(g_presFence, f, g_gameFenceEvent); }));
        IpPick::Key k; memset(&k, 0, sizeof(k)); k.id = 5; k.prev = 4; k.a = tx[2]; k.b = tx[3]; k.warp = c.warp; k.mode = c.warpFixMode; k.flags = IpPick::KeyFlags(c.flags); ip.Draw(l, k, G(3), G(10), vs, v, G(0));
        const D3D12_VIEWPORT vp = { 0, 0, (float)W, (float)H, 0, 1 }; const D3D12_RECT sc = { 0, 0, (LONG)W, (LONG)H }; auto rt = R(4); l->SetPipelineState(pso); l->RSSetViewports(1, &vp); l->RSSetScissorRects(1, &sc); l->OMSetRenderTargets(1, &rt, FALSE, nullptr);
        l->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST); l->DrawInstanced(3, 1, 0, 0); for (auto &x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter); b[5].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE; l->ResourceBarrier(6, b);
        D3D12_TEXTURE_COPY_LOCATION ds = {}, s = {}; ds.pResource = rb; ds.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; ds.PlacedFootprint.Footprint = { DXGI_FORMAT_R10G10B10A2_UNORM, W, 260, 1, (W * 4 + 255) & ~255u }; s.pResource = tx[4]; s.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; D3D12_BOX bx = { 0, 0, 0, W, 260, 1 };
        l->CopyTextureRegion(&ds, 0, 0, 0, &s, &bx); b[0] = Transition(tx[4], D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON); l->ResourceBarrier(1, b);
        Send(pres, g_presQueue, g_presFence, v); while (g_presFence->GetCompletedValue() < v) Sleep(1); uint8_t *q = nullptr; rb->Map(0, nullptr, (void **)&q); auto red = [&](int X, int Y) { return (int)(*(uint32_t *)(q + Y * ((W * 4 + 255) & ~255u) + X * 4) & 1023); };
        int l0 = -1, l1 = -1; for (int x = 0; x < (int)W; x++) if (red(x, 250) > 500) { if (l0 < 0) l0 = x; l1 = x; } printf("  between two frames, motion %ux%u: the bar at %d-%d (420-619), searches %d, used again %d\n", mw, mh, l0, l1, ip.made, ip.reused);
        CHECK(std::abs(l0 - 420) <= 1 && std::abs(l1 - 619) <= 1); CHECK(std::abs(red(530, 40) - 205) <= 2 && std::abs(red(100, 250) - 205) <= 2); rb->Unmap(0, nullptr); CHECK(g_device->GetDeviceRemovedReason() == S_OK);
        CHECK(run == 0 ? ip.made == 1 && ip.reused == 0 : run == 1 ? ip.made == 1 && ip.reused == 1 : ip.made == 2);
    }
    ip.Free();
}
// 1.0.80 t65: what moves by itself with vectors made from the camera (WarpGpu::RecordOwn): someone in stripes walks 24 pixels right in front of a
// scene that goes 200 left; the vectors say -200 for him too, marked. His own motion has to come out, and nothing else change.
static void Own(PFN_D3DCompile comp)
{
    ID3DBlob *w[kWarpShN] = {}, *own[5] = {}; for (int i = 0; i < kWarpShN; i++) CHECK(Compile(comp, kWarpEntry[i], "ps_5_0", &w[i])); for (int i = 0; i < 5; i++) CHECK(Compile(comp, kShEntry[kShOwn + i], "ps_5_0", &own[i]));
    ID3D12RootSignature *rs = nullptr; CHECK(MakeRootSig(g_device, &rs, false));
    ID3D12DescriptorHeap *rh = nullptr, *vh = nullptr; D3D12_DESCRIPTOR_HEAP_DESC d = { D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 4, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0 }; g_device->CreateDescriptorHeap(&d, IID_PPV_ARGS(&rh));
    d = { D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 4 + WarpGpu::kSrvCount, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0 }; g_device->CreateDescriptorHeap(&d, IID_PPV_ARGS(&vh)); const UINT vs = g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto R = [&](int i) { auto h = rh->GetCPUDescriptorHandleForHeapStart(); h.ptr += i * rstep; return h; }; auto G = [&](int i) { auto h = vh->GetGPUDescriptorHandleForHeapStart(); h.ptr += i * vs; return h; };
    WarpGpu wg; CHECK(wg.Init(g_device, rs, g_shBlob[0], w, vh, 4, W, H, nullptr, nullptr, nullptr, nullptr, own)); CHECK(wg.OwnOk()); if (!wg.OwnOk()) return;
    const UINT FW = W / 2, FH = H / 2; ID3D12Resource *tx[4];                 // 0 new, 1 old, 2 new's motion, 3 old's
    for (int i = 0; i < 4; i++) { tx[i] = Tex(i < 2 ? W : FW, i < 2 ? H : FH, i < 2 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R16G16B16A16_FLOAT, true); g_device->CreateRenderTargetView(tx[i], nullptr, R(i)); auto h = vh->GetCPUDescriptorHandleForHeapStart(); h.ptr += i * vs; g_device->CreateShaderResourceView(tx[i], nullptr, h); }
    for (int run = 0; run < 3; run++)                    // (the last with a frame left out: the vectors stay one frame's)
    {
        const int apart = run == 2 ? 2 : 1, step = 24 * apart; const UINT64 nid = run == 0 ? 5 : run == 1 ? 6 : 8, oid = run == 0 ? 4 : run == 1 ? 5 : 6;
        ID3D12GraphicsCommandList *l = Open(pres, g_presFence); D3D12_RESOURCE_BARRIER b[4];
        for (int i = 0; i < 4; i++) { b[i] = Transition(tx[i], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET); } l->ResourceBarrier(4, b);
        for (int i = 0; i < 4; i++)
        {
            const int at = 400 + run * 24 - (i & 1 ? step : 0) + (run == 2 ? 24 : 0); const float bg[4] = { .25f, .3f, .3f, 1 }, mv[4] = { -200.0f / W, 0, 1, .1f }, who[4] = { -200.0f / W, 0, 0, .5f };
            l->ClearRenderTargetView(R(i), i < 2 ? bg : mv, 0, nullptr);
            if (i < 2) for (int k = 0; k < 40; k++) { const float t = .1f + .8f * ((k * 7) % 11) / 10.0f, c[4] = { t, t, t, 1 }; const D3D12_RECT r = { at, 100 + k * 10, at + 120, 110 + k * 10 }; l->ClearRenderTargetView(R(i), c, 1, &r); const float c2[4] = { 1 - t, t, .5f, 1 }; const D3D12_RECT r2 = { at + (k * 13) % 80, 100 + k * 10, at + (k * 13) % 80 + 30, 110 + k * 10 }; l->ClearRenderTargetView(R(i), c2, 1, &r2);
                                              const D3D12_RECT s = { (LONG)((k * 97) % W), 0, (LONG)((k * 97) % W + 9), (LONG)H }; if (s.right < at || s.left > at + 120) l->ClearRenderTargetView(R(i), c2, 1, &s); }
            else { const D3D12_RECT r = { at / 2, 50, at / 2 + 60, 250 }; l->ClearRenderTargetView(R(i), who, 1, &r); }
        }
        for (auto &x : b) { x.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET; x.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE; } l->ResourceBarrier(4, b);
        Constants c; memset(&c, 0, sizeof(c)); l->SetDescriptorHeaps(1, &vh); l->SetGraphicsRootSignature(rs); l->SetGraphicsRoot32BitConstants(0, sizeof(c) / 4, &c, 0); for (int i = 1; i < 14; i++) if (i != 9 && i != 8 && i != 10 && i != 13) l->SetGraphicsRootDescriptorTable(i, G(0));
        l->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST); if (run) wg.ownId[0] = wg.ownId[1] = 0;
        wg.RecordOwn(l, G(0), G(2), G(1), G(3), tx[2], nid, oid, 7, false); CHECK(wg.OwnMade(nid, oid)); D3D12_GPU_DESCRIPTOR_HANDLE got = {}; wg.MixFor(nid, 7, got); CHECK(got.ptr != 0);
        for (auto &x : b) { x.Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE; x.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON; } l->ResourceBarrier(4, b);
        ID3D12Resource *m = wg.mix[wg.mixCur]; D3D12_RESOURCE_BARRIER mb = Transition(m, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE); l->ResourceBarrier(1, &mb);
        const UINT pitch = (FW * 8 + 255) & ~255u; D3D12_TEXTURE_COPY_LOCATION ds = {}, s = {}; ds.pResource = rb; ds.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; ds.PlacedFootprint.Footprint = { DXGI_FORMAT_R16G16B16A16_FLOAT, FW, FH, 1, pitch }; s.pResource = m; s.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        l->CopyTextureRegion(&ds, 0, 0, 0, &s, nullptr); std::swap(mb.Transition.StateBefore, mb.Transition.StateAfter); l->ResourceBarrier(1, &mb);
        const UINT64 v = ++g_presFenceVal; Send(pres, g_presQueue, g_presFence, v); while (g_presFence->GetCompletedValue() < v) Sleep(1); uint8_t *q = nullptr; rb->Map(0, nullptr, (void **)&q);
        auto half = [](uint16_t h) { const int e = h >> 10 & 31; const float f = e ? ldexpf(1024 + (h & 1023), e - 25) : ldexpf(h & 1023, -24); return h & 32768 ? -f : f; };
        const int at = (400 + run * 24 + (run == 2 ? 24 : 0)) / 2; int in = 0, off = 0, out = 0, wrong = 0; for (int y = 0; y < (int)FH; y++) for (int x = 0; x < (int)FW; x++) { const uint16_t *p = (const uint16_t *)(q + y * pitch) + 4 * x; const float mx = half(p[0]) * W, my = half(p[1]) * H; const bool who = x >= at && x < at + 60 && y >= 50 && y < 250; (who ? in : out)++; if (who ? fabsf(mx - 24) > 1 || fabsf(my) > 1 || half(p[2]) < 1.5f : fabsf(mx + 200) > .5f || half(p[2]) != 1.0f) (who ? off : wrong)++; }
        printf("  what moves by itself, %d frame(s) apart: %.1f%% of it off its motion, %d places of the rest changed\n", apart, 100.0 * off / in, wrong); CHECK(off < 0.03 * in && wrong == 0); rb->Unmap(0, nullptr); CHECK(g_device->GetDeviceRemovedReason() == S_OK);
    }
    wg.Release();
}
static void Find()
{
    find = true; g_shared.hudFind = 0; g_shared.hudLens = 0; Play(1.5, false); CHECK(hudAll > 0 && hudIn == 0 && hudWrong == 0);
    g_shared.hudFind = 1; const int f0 = frames; Play(3.0, false); printf("a HUD never captured: %d frames, %.1f%% of it held, %.3f%% of the rest\n", frames - f0, 100.0 * hudIn / std::max(1, hudOf), 100.0 * hudWrong / std::max(1, hudAll));
    CHECK(hudIn > 0.5 * hudOf); CHECK(hudWrong < 0.005 * hudAll); Alive("a HUD found from the picture"); CHECK(!gmo::stillhud::failed);
    for (int i = 0; i < 10; i++) { lpause::hold = i & 1; Play(0.2, false); } lpause::hold = false; Play(8, false); Alive("and with loads in between"); printf("  %.1f%% of it held, %.3f%% of the rest, %d frames\n", 100.0 * hudIn / std::max(1, hudOf), 100.0 * hudWrong / std::max(1, hudAll), frames - f0); CHECK(hudIn > 0.4 * hudOf); g_shared.hudLens = 1;
    if (gmo::lens12::w.one[0].r == 2 && gmo::lens12::texReady)                 // t55: with the lens found before (Lens()): the HUD is marked where the finished picture has it
    {
        gmo::lens12::w.nextT = Now() + 1000; gmo::stillhud::keepSeq = 0; Play(6, false); CHECK(gmo::lens12::Tex() != nullptr);
        printf("  with a lens: %.1f%% of it held, %.3f%% of the rest\n", 100.0 * hudIn / std::max(1, hudOf), 100.0 * hudWrong / std::max(1, hudAll)); CHECK(hudIn > 0.4 * hudOf); CHECK(hudWrong < 0.01 * hudAll);
    }
    // 1.1.0 t74: the HUD on Automatic in a game nobody has set up: looked for in the picture without a setting of its own
    g_shared.hudLens = 0; g_shared.hudFind = 0; g_shared.hudAuto = 1; gmo::stillhud::keepSeq = 0; Play(6, false);
    printf("  Automatic: %.1f%% of it held, %.3f%% of the rest\n", 100.0 * hudIn / std::max(1, hudOf), 100.0 * hudWrong / std::max(1, hudAll)); CHECK(hudIn > 0.4 * hudOf); CHECK(hudWrong < 0.01 * hudAll); g_shared.hudAuto = 0;
    // t87: a HUD texture captured and something standing still that isn't in it (Dead Space's crosshair): only where the game is known for it
    auto dots = [&](int k) { g_shared.hudAuto = 1; hauto::what = k; gmo::stillhud::keepSeq = 0; Play(1, true); Play(6, true); return 100.0 * hudIn / std::max(1, hudOf); };
    const double without = dots(hauto::kTex), with = dots(hauto::kTex | hauto::kStill);
    printf("  beside a captured HUD texture: %.1f%% held without the search, %.1f%% with it, %.3f%% of the rest\n", without, with, 100.0 * hudWrong / std::max(1, hudAll));
    CHECK(without == 0.0); CHECK(with > 40.0); CHECK(hudWrong < 0.01 * hudAll); CHECK(gmo::LayerNow() == 4); g_shared.hudAuto = 0; hauto::what = hauto::kTex;
    // t88: a hologram beside a weapon that sways, and a counter of its HUD texture over it: both move with the weapon
    {
        static const hauto::Known g = { "test", hauto::kTex | hauto::kRide | hauto::kRideUi, 0, 1, 1, 0, 0, .5f }; const hauto::Known *was = hauto::game;
        g_shared.hudAuto = 1; hauto::game = &g; hauto::what = hauto::kTex; weapon = true; gmo::stillhud::keepSeq = 0; Play(3, true); const double a = 100.0 * rideIn / std::max(1, rideOf), b = 100.0 * cntIn / std::max(1, cntOf); const float h0 = cntHeld;
        hauto::what = g.what; gmo::stillhud::keepSeq = 0; Play(3, true); uiFrames = uiOff = uiGone = uiHeld = 0; rideSum = rideOfSum = 0; PlayN(70); const double c = 100.0 * rideSum / std::max(1L, rideOfSum), e = 100.0 * cntIn / std::max(1, cntOf);
        printf("  on a weapon: the hologram %.0f%% with it without, %.0f%% with; the counter %.0f%%, %.0f%% (held %.2f, %.2f; %d of 256 points); elsewhere %d\n", a, c, b, e, h0, cntHeld, gmo::stillhud::hudPoints.load(), rideWrong);
        CHECK(a < 10); CHECK(c > 60);     /* over all frames: right after a turn of the sway it isn't with it */ printf("    the counter: %d frames with its texture, in %d not with the weapon; %d frames where the copy was over 0.5 s old\n", uiFrames, uiOff, uiGone); CHECK(uiFrames > 20 && uiOff == 0); CHECK(h0 == 1.0f); CHECK(cntHeld == 0.0f); CHECK(rideWrong < 50); Alive("what rides on a weapon");
        hauto::what = hauto::kTex | hauto::kRide; gmo::stillhud::keepSeq = 0; Play(1, true); rideSum = rideOfSum = 0; memset(rideHist, 0, sizeof(rideHist)); PlayN(90); printf("  the hologram alone: %.0f%% over all frames, the HUD texture's held %.2f; frames by tenths of it:", 100.0 * rideSum / std::max(1l, rideOfSum), cntHeld); for (int h : rideHist) printf(" %d", h); printf("\n"); CHECK(rideSum > 0.6 * rideOfSum);   // (stripes in every colour, a tenth as many frames a second as a game) CHECK(cntHeld == 1.0f);
        weapon = false; hauto::game = was; hauto::what = hauto::kTex; g_shared.hudAuto = 0;
    }
    find = false; g_shared.hudFind = 0; Play(0.5);
}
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
#ifdef SHADERS_IN
    { ID3DBlob *was[kShN]; HMODULE dc = LoadLibraryA("d3dcompiler_47.dll"); const uint64_t k = ShaderKey(); CHECK(!ShaderBuiltIn(dc, k + 1)); CHECK(ShaderBuiltIn(dc, k)); bool all = true; for (int i = 0; i < kShN; i++) { all = all && g_shBlob[i]; was[i] = g_shBlob[i]; g_shBlob[i] = nullptr; } CHECK(all); for (auto *b : was) if (b) b->Release(); }
#endif
    { HMODULE dc = LoadLibraryA("d3dcompiler_47.dll"); auto f = (PFN_D3DCompile)(void *)GetProcAddress(dc, "D3DCompile"); for (int i : { 0, (int)kShRide, (int)kShRide + 1, (int)kShWarpGame, (int)kShWarpHud, (int)kShWarpHudLayer, kShLensLook, kShLensBend, kShStill, kShStill + 1 }) CHECK(Compile(f, kShEntry[i], kShTarget[i], &g_shBlob[i])); g_shDone = 1; }
    g_shared.enabled = 1; g_shared.fillAuto = 0; g_shared.hudAuto = 0; g_shared.frameWarp = 1; g_shared.warpGame = 1; g_shared.warpInterp = 0; g_shared.hudFromDlss = 0; g_status.warpOn = 2; g_status.managed = 1; g_active = true; g_running = true; g_lastPresentT = 0.0;
    gmo::state = 1;

    if (getenv("LENS_FIRST")) { Play(1); Lens(); printf("%d checks, %d failed\n", checks, bad); fflush(stdout); TerminateProcess(GetCurrentProcess(), bad); }
    if (getenv("FIND_FIRST")) { Own((PFN_D3DCompile)(void *)GetProcAddress(LoadLibraryA("d3dcompiler_47.dll"), "D3DCompile")); Play(1); if (atoi(getenv("FIND_FIRST")) > 1) Lens(); Find(); printf("%d checks, %d failed\n", checks, bad); fflush(stdout); TerminateProcess(GetCurrentProcess(), bad); }
    if (getenv("TIMES_FIRST")) { Play(1); Times(); printf("%d checks, %d failed\n", checks, bad); fflush(stdout); TerminateProcess(GetCurrentProcess(), bad); }
    if (getenv("CAP_FIRST"))                                                 // t81: a frame capture with frame warp at work, and without it
    {
        snprintf(g_logPath, sizeof(g_logPath), "BFIPresenter_log.csv"); Play(1);
        auto files = [] { WIN32_FIND_DATAA fd; int n = 0; HANDLE h = FindFirstFileA("BFICapture_*.bfc", &fd); if (h != INVALID_HANDLE_VALUE) { do n++; while (FindNextFileA(h, &fd)); FindClose(h); } return n; }; const int had = files();   // (an earlier run's)
        for (int k = 0; k < 2; k++)
        {
            g_shared.frameWarp = k ? 0 : 1; Play(1); gmo::fcap::Ask(); gmo::fcap::dueT = Now(); gmo::fcap::movedT = 0.0; const double t = Now(); while (gmo::fcap::busy.load() || Now() - t < 1.5) { Play(0.1); if (Now() - t > 20) break; } CHECK(!gmo::fcap::busy.load());
            WIN32_FIND_DATAA fd; int n = 0; HANDLE h = FindFirstFileA("BFICapture_*.bfc", &fd); if (h != INVALID_HANDLE_VALUE) { do { n++; if (strstr(fd.cFileName, "_1.bfc")) { char b[3000] = {}; FILE *f = fopen(fd.cFileName, "rb"); fread(b, 1, 2999, f); fclose(f); printf("%s%s", strstr(b, "picture=") ? "picture " : "NO PICTURE ", strstr(b, "vectors=") ? "vectors " : ""); printf("%s%s\n", strstr(b, "hudtex=") ? "hudtex " : "", strstr(b, "hudalpha=") ? "hudalpha" : ""); } } while (FindNextFileA(h, &fd)); FindClose(h); } printf("%d files\n", n); CHECK(n == had + 6 * (k + 1)); Sleep(1100);
        }
        Alive("captures made"); printf("%d checks, %d failed\n", checks, bad); fflush(stdout); TerminateProcess(GetCurrentProcess(), bad);
    }
    if (getenv("MOTION_FIRST")) { Play(1); MotionLog(); printf("%d checks, %d failed\n", checks, bad); fflush(stdout); TerminateProcess(GetCurrentProcess(), bad); }
    if (getenv("PAIRS_FIRST")) { Play(1); Pairs(); printf("%d checks, %d failed\n", checks, bad); fflush(stdout); TerminateProcess(GetCurrentProcess(), bad); }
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
    Own((PFN_D3DCompile)(void *)GetProcAddress(LoadLibraryA("d3dcompiler_47.dll"), "D3DCompile"));
    Between((PFN_D3DCompile)(void *)GetProcAddress(LoadLibraryA("d3dcompiler_47.dll"), "D3DCompile"));
    ipbrake::Second(true, 6.0, 60); ipbrake::Second(true, 6.0, 60); CHECK(!ipbrake::on.load()); CHECK(ipbrake::Second(true, 6.0, 60) && ipbrake::on.load()); ipbrake::on = false;
    ipbrake::Second(true, 6.0, 60); ipbrake::Second(true, 1.0, 60); ipbrake::Second(true, 6.0, 60); CHECK(!ipbrake::Second(true, 6.0, 60));
    if (getenv("PAIRS_FIRST") == nullptr) Pairs();
    Times();
    CHECK(RfxSpan(0, 1798812042165100ull) < 0 && RfxSpan(1798812042155100ull, 1798812042165100ull) == 10.0 && RfxSpan(5, 4) < 0 && RfxSpan(1798812042165100ull, 0) < 0);   // t79
    MotionLog();
    Lens();
    Find();
    ReleaseFrameResources(); CHECK(g_device->GetDeviceRemovedReason() == S_OK);
    printf("%d checks, %d failed\n", checks, bad); fflush(stdout); TerminateProcess(GetCurrentProcess(), bad); return 0;
}
