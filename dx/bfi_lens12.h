// dx/bfi_lens12.h -- included in bfi_presenter.cpp (namespace gmo): the lens of common/bfi_lens.h on DX12 (1.0.80 t47).
//
// One map, from the frame before ReShade's effects to the finished picture: the game's HUD, its vectors and what stands still are all
// where they were before the effects. Recorded into the list that copies the game's frame (the submit lock is held).
namespace lens12
{
static lens::Watch w;
static ID3D12Resource *tex = nullptr, *half = nullptr, *back = nullptr, *up = nullptr;
static ID3D12PipelineState *psoLook = nullptr, *psoBend = nullptr;
static DXGI_FORMAT bendFmt = DXGI_FORMAT_UNKNOWN;
static const uint8_t *backP = nullptr; static uint8_t *upP = nullptr;
static UINT backPitch = 0;
static UINT64 at = 0;                                    // the game fence's value the copy is done at
static int step = 0;                                     // 0 idle, 1 being copied, 2 compared by the thread
static bool failed = false, texReady = false;
static const UINT kSrv = 24 * kStage, kRtv = kStage + 3 + kLayerN + 7;    // two blocks of eight views a slot; the half-size target, then the slots' frames
constexpr UINT kUpPitch = 256;

static ID3D12Resource *Tex() { return g_shared.hudLens && w.one[0].r == 2 && texReady ? tex : nullptr; }
static void Release()                                    // the queue is idle
{
    w.Reset(); step = 0; failed = false; texReady = false; backP = nullptr; upP = nullptr;
    SafeRelease(tex); SafeRelease(half); SafeRelease(back); SafeRelease(up); SafeRelease(psoLook); SafeRelease(psoBend); bendFmt = DXGI_FORMAT_UNKNOWN;
}
static bool Pipe(int sh, DXGI_FORMAT f, ID3D12PipelineState **out)
{
    if (!g_shBlob[sh] || !g_shBlob[0] || !rs) return false;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = rs;
    pd.VS = { g_shBlob[0]->GetBufferPointer(), g_shBlob[0]->GetBufferSize() }; pd.PS = { g_shBlob[sh]->GetBufferPointer(), g_shBlob[sh]->GetBufferSize() };
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL; pd.SampleMask = UINT_MAX;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE; pd.RasterizerState.DepthClipEnable = TRUE;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; pd.NumRenderTargets = 1; pd.RTVFormats[0] = f; pd.SampleDesc.Count = 1;
    return SUCCEEDED(g_device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(out)));
}
static ID3D12Resource *Buf(D3D12_HEAP_TYPE t, UINT64 n)
{
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = t;
    D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = n; d.Height = d.DepthOrArraySize = d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource *r = nullptr;
    return SUCCEEDED(g_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, t == D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&r))) ? r : nullptr;
}
static ID3D12Resource *Image(UINT W, UINT H, DXGI_FORMAT f, D3D12_RESOURCE_FLAGS fl)
{
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = W; d.Height = H; d.DepthOrArraySize = d.MipLevels = 1; d.Format = f; d.SampleDesc.Count = 1; d.Flags = fl;
    ID3D12Resource *r = nullptr;
    return SUCCEEDED(g_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&r))) ? r : nullptr;
}
static DXGI_FORMAT Fmt(ID3D12Resource *r) { const DXGI_FORMAT f = r->GetDesc().Format; return ColorView(f) != DXGI_FORMAT_UNKNOWN ? ColorView(f) : f; }
// One full-size triangle into rtv k; block 0 or 1 of the slot's views
static void Draw(ID3D12GraphicsCommandList *l, ID3D12PipelineState *p, UINT s, int block, UINT k, UINT W, UINT H, ID3D12Resource *t7, ID3D12Resource *t8, ID3D12Resource *t9, UINT flags)
{
    D3D12_CPU_DESCRIPTOR_HANDLE c = srvHeap->GetCPUDescriptorHandleForHeapStart(); D3D12_GPU_DESCRIPTOR_HANDLE g = srvHeap->GetGPUDescriptorHandleForHeapStart();
    c.ptr += (SIZE_T)(kSrv + 16 * s + 8 * block) * srvStride; g.ptr += (UINT64)(kSrv + 16 * s + 8 * block) * srvStride;
    D3D12_SHADER_RESOURCE_VIEW_DESC sv = {}; sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sv.Texture2D.MipLevels = 1;
    ID3D12Resource *v[8] = { nullptr, nullptr, t7, t8, t9, nullptr, nullptr, nullptr };
    for (int i = 0; i < 8; i++) { sv.Format = v[i] ? Fmt(v[i]) : DXGI_FORMAT_R8G8B8A8_UNORM; D3D12_CPU_DESCRIPTOR_HANDLE h = c; h.ptr += (SIZE_T)i * srvStride; g_device->CreateShaderResourceView(v[i], &sv, h); }
    GConsts gc = {}; gc.flags = flags;
    D3D12_CPU_DESCRIPTOR_HANDLE rt = rtvHeap->GetCPUDescriptorHandleForHeapStart(); rt.ptr += (SIZE_T)k * rtvStride;
    const D3D12_VIEWPORT vp = { 0.0f, 0.0f, (float)W, (float)H, 0.0f, 1.0f }; const D3D12_RECT sc = { 0, 0, (LONG)W, (LONG)H };
    l->SetDescriptorHeaps(1, &srvHeap); l->SetGraphicsRootSignature(rs); l->SetPipelineState(p);
    l->SetGraphicsRoot32BitConstants(0, sizeof(GConsts) / 4, &gc, 0); l->SetGraphicsRootDescriptorTable(1, g);
    l->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST); l->RSSetViewports(1, &vp); l->RSSetScissorRects(1, &sc);
    l->OMSetRenderTargets(1, &rt, FALSE, nullptr); l->DrawInstanced(3, 1, 0, 0);
}
static void Target(ID3D12Resource *r, UINT k, DXGI_FORMAT f)
{
    D3D12_CPU_DESCRIPTOR_HANDLE rt = rtvHeap->GetCPUDescriptorHandleForHeapStart(); rt.ptr += (SIZE_T)k * rtvStride;
    D3D12_RENDER_TARGET_VIEW_DESC d = {}; d.Format = f; d.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    g_device->CreateRenderTargetView(r, &d, rt);
}
// The finished frame is in slot s, pre the one from before ReShade's effects (both COMMON)
static void Look(ID3D12GraphicsCommandList *l, UINT s, ID3D12Resource *pre)
{
    if (failed || !g_shared.hudLens || !pso || !srvHeap || !rtvHeap) return;
    if (step == 2)
    {
        if (!w.done.load()) return;
        step = 0;
        if (w.Finish(Now()) & 1)
        {
            if (!tex) { tex = Image(lens::PW, lens::PH, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_NONE); up = Buf(D3D12_HEAP_TYPE_UPLOAD, kUpPitch * lens::PH); D3D12_RANGE none = { 0, 0 }; if (!tex || !up || FAILED(up->Map(0, &none, (void **)&upP))) { failed = true; return; } }
            float m[lens::PH * lens::PW]; w.Pack(0, m);
            for (int y = 0; y < lens::PH; y++) memcpy(upP + (size_t)y * kUpPitch, m + (size_t)y * lens::PW, lens::PW * 4);   // (the copy before is long done: half a second and a read back since)
            D3D12_RESOURCE_BARRIER b = Transition(tex, texReady ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST); l->ResourceBarrier(1, &b);
            D3D12_TEXTURE_COPY_LOCATION d = {}, f = {}; d.pResource = tex; d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            f.pResource = up; f.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; f.PlacedFootprint.Footprint = { DXGI_FORMAT_R32_FLOAT, (UINT)lens::PW, (UINT)lens::PH, 1, kUpPitch };
            l->CopyTextureRegion(&d, 0, 0, 0, &f, nullptr);
            b = Transition(tex, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); l->ResourceBarrier(1, &b);
            texReady = true;
        }
        return;
    }
    if (step == 1)
    {
        if (g_gameFence->GetCompletedValue() < at) return;
        if (!w.Start(backP, backPitch, 4, 1)) { failed = true; step = 0; return; }
        step = 2;
        return;
    }
    if (Now() < w.nextT) return;
    const D3D12_RESOURCE_DESC sd = g_stage[s]->GetDesc(), pd = pre->GetDesc();
    const UINT W = (UINT)sd.Width, H = sd.Height;
    if (pd.Width != sd.Width || pd.Height != sd.Height || W < 900 || H < 500) { w.nextT = Now() + 5.0; return; }
    if (w.W != (int)W / 2 || w.H != (int)H / 2)
    {
        if (half) { WaitFence(g_gameFence, g_gameFenceVal, g_gameFenceEvent); if (back) back->Unmap(0, nullptr); SafeRelease(half); SafeRelease(back); backP = nullptr; }
        w.Reset(); w.W = (int)W / 2; w.H = (int)H / 2;
        backPitch = (W / 2 * 8 + 255) & ~255u;
        half = Image(W / 2, H / 2, DXGI_FORMAT_R16G16B16A16_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET); back = Buf(D3D12_HEAP_TYPE_READBACK, (UINT64)backPitch * (H / 2));
        if (!half || !back || FAILED(back->Map(0, nullptr, (void **)&backP)) || (!psoLook && !Pipe(kShLensLook, DXGI_FORMAT_R16G16B16A16_UNORM, &psoLook))) { failed = true; return; }
        half->SetName(L"BFI lens: the frames at half size"); Target(half, kRtv, DXGI_FORMAT_R16G16B16A16_UNORM);
    }
    D3D12_RESOURCE_BARRIER b[3] = { Transition(g_stage[s], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE), Transition(pre, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                                    Transition(half, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET) };
    l->ResourceBarrier(3, b);
    Draw(l, psoLook, s, 0, kRtv, W / 2, H / 2, nullptr, g_stage[s], pre, StageFormat() == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8u : 0u);
    for (int i = 0; i < 2; i++) std::swap(b[i].Transition.StateBefore, b[i].Transition.StateAfter);
    b[2] = Transition(half, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
    l->ResourceBarrier(3, b);
    D3D12_TEXTURE_COPY_LOCATION d = {}, f = {}; f.pResource = half; f.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    d.pResource = back; d.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; d.PlacedFootprint.Footprint = { DXGI_FORMAT_R16G16B16A16_UNORM, W / 2, H / 2, 1, backPitch };
    l->CopyTextureRegion(&d, 0, 0, 0, &f, nullptr);
    b[2] = Transition(half, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON); l->ResourceBarrier(1, &b[2]);
    at = g_gameFenceVal + 1; step = 1;
}
// The frame from before ReShade's effects bent as the finished picture is, into slot s's own texture. false: not bent, to be copied
static bool Bend(ID3D12GraphicsCommandList *l, UINT s, ID3D12Resource *pre, ID3D12Resource *to)
{
    ID3D12Resource *m = Tex();
    if (failed || !m || !pso || !(to->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET)) return false;
    const DXGI_FORMAT f = Fmt(to);
    if (psoBend && bendFmt != f) return false;           // (another format: only after everything was made anew)
    if (!psoBend) { if (!Pipe(kShLensBend, f, &psoBend)) { failed = true; return false; } bendFmt = f; }
    const D3D12_RESOURCE_DESC d = to->GetDesc();
    Target(to, kRtv + 1 + s, f);
    D3D12_RESOURCE_BARRIER b[2] = { Transition(pre, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE), Transition(to, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET) };
    l->ResourceBarrier(2, b);
    Draw(l, psoBend, s, 1, kRtv + 1 + s, (UINT)d.Width, d.Height, m, pre, nullptr, 0);
    for (D3D12_RESOURCE_BARRIER &x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
    l->ResourceBarrier(2, b);
    return true;
}
}
