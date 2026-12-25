// BFI Presenter -- the strips common/bfi_fgmatch.h compares, read back on Direct3D 12 (1.0.80 t8; part of bfi_presenter.cpp, inside
// namespace gmo; everything here under lk). FrameWarpGameMotionFGPicture=0: by time alone, as before.
namespace fgs
{
static const int kO = 8, kF = 8, kMark = 18;             // outputs and shown frames kept, and the GPU's marker for the outputs
struct Slot { ID3D12Resource *rb = nullptr; uint8_t *map = nullptr; UINT64 size = 0, id = 0, fence = 0; UINT w = 0, h = 0, pitch = 0; int bpp = 0; fgm::Kind kind = fgm::kNone; bool pend = false; };
static Slot o[kO], f[kF];
static fgm::Strip out[kO], shown;
static fgm::Count count;
static UINT64 k = 0;                                     // shown frames counted
static UINT outW = 0, outH = 0;                          // the shown frame's size: an output of another size isn't it
static int  matched = 0, other = 0, of = 0;              // for the log
static double logT = 0.0;

static fgm::Kind KindOf(DXGI_FORMAT x, int &bpp)
{
    bpp = 4;
    switch (x)
    {
    case DXGI_FORMAT_R11G11B10_FLOAT: return fgm::kR11G11B10F;
    case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R16G16B16A16_TYPELESS: bpp = 8; return fgm::kRGBA16F;
    case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R10G10B10A2_TYPELESS: return fgm::kRGB10;
    case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_R8G8B8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_TYPELESS: return fgm::kRGBA8;
    default: return fgm::kNone;
    }
}
static bool Want() { return g_shared.warpFgPic && g_shared.warpGameFg && g_status.fgActive && !g_dx11.load(); }
// The strip of r (in state st) into a slot: a third of the width, above the middle, where the HUD and a character seldom are.
static bool Copy(ID3D12GraphicsCommandList *cl, ID3D12Resource *r, D3D12_RESOURCE_STATES st, Slot &s)
{
    const D3D12_RESOURCE_DESC d = r->GetDesc();
    int bpp = 0;
    const fgm::Kind kd = KindOf(d.Format, bpp);
    s.pend = false;
    if (kd == fgm::kNone || d.SampleDesc.Count != 1 || d.Width < 960 || d.Height < 480) return false;
    const UINT w = (UINT)d.Width / 3 / fgm::kGW * fgm::kGW, h = std::max(1u, d.Height / 16 / fgm::kGH) * fgm::kGH, x = ((UINT)d.Width - w) / 2 & ~3u, y = d.Height * 3 / 10 & ~3u;
    const UINT pitch = (w * bpp + 255u) & ~255u; const UINT64 size = (UINT64)pitch * h;
    if (w < (UINT)fgm::kGW) return false;
    if (!s.rb || s.size < size)
    {
        if (s.rb) retired.push_back({ s.rb, Now() });
        s.rb = nullptr; s.map = nullptr; s.size = 0;
        D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = size; bd.Height = 1; bd.DepthOrArraySize = 1;
        bd.MipLevels = 1; bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(g_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&s.rb)))) { s.rb = nullptr; return false; }
        if (FAILED(s.rb->Map(0, nullptr, (void **)&s.map)) || !s.map) { SafeRelease(s.rb); s.map = nullptr; return false; }
        s.size = size;
    }
    D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {};
    dst.pResource = s.rb; dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Footprint.Format = d.Format; dst.PlacedFootprint.Footprint.Width = w; dst.PlacedFootprint.Footprint.Height = h;
    dst.PlacedFootprint.Footprint.Depth = 1; dst.PlacedFootprint.Footprint.RowPitch = pitch;
    src.pResource = r; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; src.SubresourceIndex = 0;
    const D3D12_BOX box = { x, y, 0, x + w, y + h, 1 };
    D3D12_RESOURCE_BARRIER b = Transition(r, st, D3D12_RESOURCE_STATE_COPY_SOURCE);
    if (st != D3D12_RESOURCE_STATE_COPY_SOURCE) cl->ResourceBarrier(1, &b);
    cl->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    if (st != D3D12_RESOURCE_STATE_COPY_SOURCE) cl->ResourceBarrier(1, &b);
    s.w = w; s.h = h; s.pitch = pitch; s.bpp = bpp; s.kind = kd; s.pend = true;
    return true;
}
// After the upscaler call for entry N, on its list: its output's strip.
static void Output(ID3D12GraphicsCommandList *cl, ID3D12Resource *r, D3D12_RESOURCE_STATES st, UINT64 N)
{
    if (!Want() || !N) return;
    const D3D12_RESOURCE_DESC d = r->GetDesc();
    Slot &s = o[N % kO];
    if (d.Width != outW || d.Height != outH || (s.pend && s.id == N)) return;
    EnsureMarkers();
    if (!capMk || !Copy(cl, r, st, s)) return;
    s.id = N; out[N % kO].ok = false; out[N % kO].id = 0;
    Mark(cl, kMark, (uint32_t)N);
}
// In AtPresent: the shown frame's strip (fr in COMMON), then what earlier ones say. The list's fence value comes after it.
static void Shown(ID3D12GraphicsCommandList *list, ID3D12Resource *fr, int K)
{
    const D3D12_RESOURCE_DESC d = fr->GetDesc();
    outW = (UINT)d.Width; outH = d.Height;
    Slot &s = f[k % kF];
    if (Want() && Copy(list, fr, D3D12_RESOURCE_STATE_COMMON, s)) { s.id = k; s.fence = g_gameFenceVal + 1; }
    const uint32_t done = capMkMap ? capMkMap[kMark] : 0;
    if (!done || !g_gameFence) return;
    for (int i = 0; i < kO; i++)
        if (o[i].pend && (int32_t)(done - (uint32_t)o[i].id) >= 0)
        {
            o[i].pend = false;
            fgm::Make(out[i], o[i].map, o[i].pitch, (int)o[i].w, (int)o[i].h, o[i].bpp, o[i].kind); out[i].id = o[i].id;
        }
    const UINT64 fd = g_gameFence->GetCompletedValue();
    for (UINT64 j = k >= (UINT64)kF ? k - kF + 1 : 0; j < k; j++)
    {
        Slot &q = f[j % kF];
        if (!q.pend || q.id != j || q.fence > fd) continue;
        q.pend = false;
        fgm::Make(shown, q.map, q.pitch, (int)q.w, (int)q.h, q.bpp, q.kind);
        if (!shown.ok) continue;
        if (const UINT64 N = fgm::Match(shown, out, kO)) { matched++; count.Vote(K, j, N); }
    }
}
// The rendered frame this shown one belongs to, if known: true, with it and how many shown frames short of it.
static bool Frame(int K, UINT64 newest, UINT64 &N, int &lag)
{
    static int lastK = 0;
    if (K != lastK) { lastK = K; count.Reset(); }
    uint64_t n = 0;
    if (!Want() || !count.Of(K, k, n, lag)) return false;
    if (n > newest || newest - n > 6) { count.Reset(); return false; }   // (can't be: something was skipped)
    N = n; return true;
}
static void Report(bool known, bool differs)
{
    of++; if (known && differs) other++;
    const double t = Now();
    if (t - logT < 10.0) return;
    static int logs = 0;
    if (logT > 0.0 && of > 60 && logs++ < 60)
        LOGI("BFI Presenter: frame warp with frame generation: last 10 s: %d of %d shown frames found to be the upscaler's own; which is which is %s; going by "
             "time would have been wrong for %d%s", matched, of, count.on ? "known" : "not known yet (a still picture, or an output that can't be read)", other,
             count.moved ? "" : " (the count never changed)");
    logT = t; matched = other = of = 0;
}
static void Release()
{
    for (Slot &s : o) { SafeRelease(s.rb); s = Slot(); }
    for (Slot &s : f) { SafeRelease(s.rb); s = Slot(); }
    for (fgm::Strip &s : out) s.ok = false;
    count.Reset(); outW = outH = 0;
}
}
