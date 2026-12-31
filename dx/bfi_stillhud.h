// dx/bfi_stillhud.h -- included in bfi_presenter.cpp (namespace gmo): a HUD found from the picture, where neither the game nor the HUD capture
// gives one (FrameWarpHudFromPicture, 1.0.80 t54; as the Vulkan layer's, vulkan/bfi_stillhud_vk.h). PSWarpStill0 / 1 (dx/bfi_warp.h): how often
// each place looked like HUD is counted, and what has often enough is marked in the motion just drawn (w = -2), at the game's Present.
// The frame before is a copy of our own, made only while it looks: a slot's texture may be read by the presenter's queue at that moment.
namespace stillhud
{
static bool failed = false;
static std::atomic<double> lookT{-100.0};                   // looked for last (the settings window)
static unsigned keepSeq = 0; static int cur = 0;             // the Present the kept frame is from; the count written last
static UINT fW = 0, fH = 0; static DXGI_FORMAT cF = DXGI_FORMAT_UNKNOWN; static UINT cW = 0, cH = 0;
static uint32_t nAll = 0, nHud = 0, nLook = 0; static double t0 = 0.0; static int said = 0;
static void Count(bool have, bool looked, const char *why)
{
    const double t = Now();
    if (t0 == 0.0) t0 = t;
    static const char *last = "";
    if (!have && !looked) last = failed ? "it failed" : why;
    nAll++; nHud += have; nLook += looked;
    if (looked) lookT = t;
    if (t - t0 < 10.0) return;
    if (said < 40) { said++; LOGI("BFI Presenter: HUD: last %.0f s: from the game or captured in %u of %u frames, looked for in the picture in %u%s%s", t - t0, nHud, nAll, nLook, nHud + nLook < nAll ? "; else: " : "", nHud + nLook < nAll ? last : ""); last = ""; }
    nAll = nHud = nLook = 0; t0 = t;
}
static void Fail(const char *what) { failed = true; LOGW("BFI Presenter: HUD: not looked for in the picture: %s", what); }
static GConsts Set(UINT mW, UINT mH, bool linear, bool first, bool lens)
{
    GConsts g = {}; g.outTexel[0] = 1.0f / (float)mW; g.outTexel[1] = 1.0f / (float)mH; g.flags = (linear ? 8u : 0u) | (lens ? 536870912u : 0u); g.hudMode = first ? 1u : 0u; return g;
}
static DXGI_FORMAT Fmt(DXGI_FORMAT f) { return ColorView(f) != DXGI_FORMAT_UNKNOWN ? ColorView(f) : f; }

// ---- DX12
static ID3D12Resource *count[2] = {}, *kept = nullptr;     // the counts and the frame before: to be read between uses
static ID3D12PipelineState *pso[2] = {};
static const UINT kSrv = 40 * kStage, kRtv = kStage + 3 + kLayerN + 7 + 1 + kStage;
static void Retire(ID3D12Resource *&r) { if (r) { std::lock_guard<std::mutex> l(flowLk); flowRetired.push_back({ r, Now() }); } r = nullptr; }
static void LetGo() { Retire(count[0]); Retire(count[1]); Retire(kept); keepSeq = 0; }
static UINT64 Bytes12() { return ResBytes(count[0]) + ResBytes(count[1]) + ResBytes(kept); }
static void Release()                                        // the queue is idle
{
    SafeRelease(count[0]); SafeRelease(count[1]); SafeRelease(kept); SafeRelease(pso[0]); SafeRelease(pso[1]); keepSeq = 0; failed = false;
}
static ID3D12Resource *Make(UINT W, UINT H, DXGI_FORMAT f, bool rt)
{
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = W; d.Height = H; d.DepthOrArraySize = d.MipLevels = 1; d.Format = f; d.SampleDesc.Count = 1;
    d.Flags = rt ? D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET : D3D12_RESOURCE_FLAG_NONE;
    ID3D12Resource *r = nullptr;
    return SUCCEEDED(g_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&r))) ? r : nullptr;
}
static bool Ready(ID3D12Resource *frame)
{
    if (failed || !srvHeap || !rtvHeap || !rs) return false;
    for (int i = 0; i < 2; i++)
    {
        if (pso[i]) continue;
        if (!g_shBlob[kShStill + i] || !g_shBlob[0]) { Fail("its shaders are missing"); return false; }
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = rs;
        pd.VS = { g_shBlob[0]->GetBufferPointer(), g_shBlob[0]->GetBufferSize() }; pd.PS = { g_shBlob[kShStill + i]->GetBufferPointer(), g_shBlob[kShStill + i]->GetBufferSize() };
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL; pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE; pd.RasterizerState.DepthClipEnable = TRUE;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; pd.NumRenderTargets = 1; pd.SampleDesc.Count = 1;
        pd.RTVFormats[0] = i ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8_UNORM;
        if (FAILED(g_device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso[i])))) { pso[i] = nullptr; Fail("its passes could not be created"); return false; }
    }
    const D3D12_RESOURCE_DESC d = frame->GetDesc();
    if (kept && fW == (UINT)d.Width && fH == d.Height && cF == d.Format && cW == flowW && cH == flowH) return true;
    LetGo();
    fW = (UINT)d.Width; fH = d.Height; cF = d.Format; cW = flowW; cH = flowH; cur = 0;
    kept = Make(fW, fH, cF, false);
    for (int i = 0; i < 2; i++)
    {
        count[i] = Make(cW, cH, DXGI_FORMAT_R8_UNORM, true);
        if (!count[i]) break;
        D3D12_CPU_DESCRIPTOR_HANDLE h = rtvHeap->GetCPUDescriptorHandleForHeapStart(); h.ptr += (SIZE_T)(kRtv + i) * rtvStride;
        g_device->CreateRenderTargetView(count[i], nullptr, h);
    }
    if (kept && count[0] && count[1]) return true;
    LetGo(); Fail("no memory for its textures");
    return false;
}
static void Views(ID3D12GraphicsCommandList *l, UINT s, int block, ID3D12Resource *t7, ID3D12Resource *t8, ID3D12Resource *t9, ID3D12Resource *t10, ID3D12Resource *t12)
{
    D3D12_CPU_DESCRIPTOR_HANDLE c = srvHeap->GetCPUDescriptorHandleForHeapStart(); D3D12_GPU_DESCRIPTOR_HANDLE g = srvHeap->GetGPUDescriptorHandleForHeapStart();
    c.ptr += (SIZE_T)(kSrv + 16 * s + 8 * block) * srvStride; g.ptr += (UINT64)(kSrv + 16 * s + 8 * block) * srvStride;
    D3D12_SHADER_RESOURCE_VIEW_DESC sv = {}; sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sv.Texture2D.MipLevels = 1;
    ID3D12Resource *v[8] = { nullptr, nullptr, t7, t8, t9, t10, nullptr, t12 };
    for (int i = 0; i < 8; i++)
    {
        sv.Format = v[i] ? Fmt(v[i]->GetDesc().Format) : DXGI_FORMAT_R8G8B8A8_UNORM;
        D3D12_CPU_DESCRIPTOR_HANDLE h = c; h.ptr += (SIZE_T)i * srvStride; g_device->CreateShaderResourceView(v[i], &sv, h);
    }
    l->SetGraphicsRootDescriptorTable(1, g);
}
// The motion of slot s was just drawn (flow[s] is still the render target, the viewport its size). frame: this frame (COMMON). Changes the root
// constants, the table and the pipeline: true if so.
static bool Look(ID3D12GraphicsCommandList *l, UINT s, ID3D12Resource *frame, ID3D12Resource *lens, unsigned seqNow, bool look, bool linear)
{
    if (!look || !Ready(frame)) return false;
    const bool have = keepSeq != 0 && keepSeq + 1 == seqNow;  // the frame before is there
    const bool first = !have && (keepSeq == 0 || seqNow - keepSeq > 60);
    static bool fresh = true;
    if (first) fresh = true;
    if (have)
    {
        const GConsts g = Set(cW, cH, linear, fresh, lens != nullptr);
        const int to = 1 - cur;
        D3D12_RESOURCE_BARRIER b[3] = { Transition(flow[s], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                                        Transition(count[to], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
                                        Transition(frame, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) };
        l->ResourceBarrier(3, b);
        l->SetGraphicsRoot32BitConstants(0, sizeof(GConsts) / 4, &g, 0);
        Views(l, s, 0, lens, frame, kept, count[cur], flow[s]);
        l->SetPipelineState(pso[0]);
        D3D12_CPU_DESCRIPTOR_HANDLE r = rtvHeap->GetCPUDescriptorHandleForHeapStart(), f = r; r.ptr += (SIZE_T)(kRtv + to) * rtvStride; f.ptr += (SIZE_T)s * rtvStride;
        l->OMSetRenderTargets(1, &r, FALSE, nullptr);
        l->DrawInstanced(3, 1, 0, 0);
        for (D3D12_RESOURCE_BARRIER &x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
        l->ResourceBarrier(3, b);
        Views(l, s, 1, nullptr, nullptr, nullptr, count[to], nullptr);
        l->SetPipelineState(pso[1]);
        l->OMSetRenderTargets(1, &f, FALSE, nullptr);
        l->DrawInstanced(3, 1, 0, 0);
        cur = to; fresh = false;
    }
    D3D12_RESOURCE_BARRIER k[2] = { Transition(frame, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE), Transition(kept, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST) };
    l->ResourceBarrier(2, k);
    l->CopyResource(kept, frame);
    for (D3D12_RESOURCE_BARRIER &x : k) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
    l->ResourceBarrier(2, k);
    keepSeq = seqNow;
    return have;
}
}
