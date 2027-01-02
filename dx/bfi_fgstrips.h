// BFI Presenter -- the strips common/bfi_fgmatch.h compares, read back on Direct3D 12 (1.0.80 t8; part of bfi_presenter.cpp, inside
// namespace gmo; everything here under lk). FrameWarpGameMotionFGPicture=0: by time alone, as before.
// 1.0.80 t9: the upscaler's output matched no shown frame in Control Resonant (0 of 600 every 10 s: the game's own effects come after
// it). Frame generation is handed the finished rendered frame, HUD included ("DLSSG.Backbuffer"): that is the frame shown, so its
// strip is what shown frames are compared with. The upscaler's output only tells which rendered frame that one is.
namespace fgs
{
static const int kO = 8, kF = 8, kMark = 18, kMarkB = 19;             // outputs and shown frames kept, and the GPU's marker for the outputs
struct Slot { ID3D12Resource *rb = nullptr; uint8_t *map = nullptr; UINT64 size = 0, id = 0, fence = 0; UINT w = 0, h = 0, pitch = 0; int bpp = 0; fgm::Kind kind = fgm::kNone; bool pend = false; };
static Slot o[kO], f[kF], g[kO];                         // the upscaler's outputs, shown frames, frames handed to frame generation
static fgm::Strip out[kO], fin[kO], shown;
static double finT = 0.0;                                // when the last of those was read
static double offS[3] = {}; static int offN = 0, off = 0;   // how alike a finished frame and the outputs of its number, one and two before are
static ID3D12Resource *at = nullptr;                      // 1.0.80 t10: on the GPU, the rendered frame its upscaler call was last finished for
static int behind[3] = {}, unknown = 0;                  // for the log: finished frames that were 0, 1, 2 older than the newest recorded
static int nOut = 0, nFin = 0, nShown = 0, nClear = 0; static double sBest = 0.0, sSecond = 0.0;   // for the log
static fgm::Count count;
static UINT64 k = 0;                                     // shown frames counted
static UINT outW = 0, outH = 0;                          // the shown frame's size: an output of another size isn't it
static int  matched = 0, other = 0, of = 0, knownN = 0;              // for the log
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
// 1.0.80 t20, without frame generation: two upscaler calls are waiting at every Present. Either the game is that far ahead (frame generation's
// plugin presents on a thread of its own), or a call without a Present (a load) was left over, and from then on every frame got the vectors
// of the one before it (Hellraiser). The pictures say which.
static fgm::Late late;
static bool two = false, dropOne = false; static double twoT = 0.0, lateRestT = 0.0; static int nTwo = 0, nAll = 0;
static UINT64 k1 = 0, tookN = 0, ownN[kF] = {};
static fgm::Left left; static bool putBack = false, restBad = false; static double checkT = -1.0; static int nLeft = 0, waitN = 0;   // t23: dropped at once; being checked by the pictures since; undo it
static const UINT64 kOne = 1ull << 40;                    // ids of shown frames without frame generation: apart from the others
static void Waiting(int n)                                // at each Present: how many calls are waiting
{
    nAll++; if (n >= 2) nTwo++;
    waitN = n;
    const double t = Now();
    if (left.Add(n) && g_shared.warpFgPic && !restBad && !dropOne)
    {
        dropOne = true; nLeft++; nAll = nTwo = 0; two = false; twoT = t;
        if (checkT < 0.0) { checkT = t; late.Reset(); }
        for (Slot &z : f) z.pend = false;
        static int said = 0;
        if (said++ < 40) LOGI("BFI Presenter: frame warp, the game's own motion: a frame the game made was never shown -- its upscaler call left out (%d so far)", nLeft);
    }
    if (checkT >= 0.0 && t - checkT > 20.0) checkT = -1.0;   // (no movement to tell by)
    if (t - twoT < 0.5) return;
    const bool was = two;
    two = nAll >= 8 && nTwo * 10 >= nAll * 9; nTwo = nAll = 0; twoT = t;
    if (two && !was) late.Reset();
}
static bool WantOne() { return (two || checkT >= 0.0) && g_shared.warpFgPic && !g_status.fgActive && !g_dx11.load() && (checkT >= 0.0 || Now() >= lateRestT); }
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
    const UINT pitch = (w * bpp + 255u) & ~255u; const UINT64 size = (UINT64)pitch * h + 256;   // and room for a number behind it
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
    if ((!Want() && !WantOne()) || !N) return;
    const D3D12_RESOURCE_DESC d = r->GetDesc();
    Slot &s = o[N % kO];
    if (d.Width != outW || d.Height != outH || (s.pend && s.id == N)) return;
    EnsureMarkers();
    if (!capMk || !Copy(cl, r, st, s)) return;
    s.id = N; out[N % kO].ok = false; out[N % kO].id = 0;
    Mark(cl, kMark, (uint32_t)N);
}
// After the upscaler's call for rendered frame N, on its list: noted on the GPU when it gets there.
static void Reached(ID3D12GraphicsCommandList *cl, UINT64 N)
{
    if (!at)
    {
        D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = 256; bd.Height = 1; bd.DepthOrArraySize = 1;
        bd.MipLevels = 1; bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(g_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&at)))) { at = nullptr; return; }
    }
    ID3D12GraphicsCommandList2 *c2 = nullptr;
    if (FAILED(cl->QueryInterface(__uuidof(ID3D12GraphicsCommandList2), (void **)&c2)) || !c2) return;
    D3D12_WRITEBUFFERIMMEDIATE_PARAMETER p = { at->GetGPUVirtualAddress(), (UINT32)N };
    D3D12_WRITEBUFFERIMMEDIATE_MODE m = D3D12_WRITEBUFFERIMMEDIATE_MODE_MARKER_OUT;
    c2->WriteBufferImmediate(1, &p, &m);                 // (a buffer: promoted from COMMON, and back after the list)
    c2->Release();
}
// After frame generation's own call: the finished rendered frame it was handed (in the shader-read state it was read in).
static void Finished(ID3D12GraphicsCommandList *cl, ID3D12Resource *r, UINT64 N)
{
    if (!Want() || !N) return;
    const D3D12_RESOURCE_DESC d = r->GetDesc();
    Slot &s = g[N % kO];
    if (d.Width != outW || d.Height != outH || s.id == N) return;
    EnsureMarkers();
    if (!capMk || !Copy(cl, r, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, s)) return;
    if (at) cl->CopyBufferRegion(s.rb, (UINT64)s.pitch * s.h, at, 0, 4);   // which frame the GPU is at as frame generation runs: this one
    s.id = N; fin[N % kO].ok = false; fin[N % kO].id = 0;
    Mark(cl, kMarkB, (uint32_t)N);
}
// A finished frame just read, against the outputs around it: is it the newest one recorded when it was handed over, or an older one?
static void Offset(const fgm::Strip &x)
{
    double a[3]; int n = 0;
    for (int d = 0; d < 3 && x.id > (UINT64)d; d++)
    {
        const fgm::Strip &q = out[(x.id - d) % kO];
        if (!q.ok || q.id != x.id - d) return;
        a[n++] = fgm::Alike(x, q);
    }
    if (n < 3 || std::max(a[0], std::max(a[1], a[2])) - std::min(a[0], std::min(a[1], a[2])) < 0.1) return;   // (still)
    for (int d = 0; d < 3; d++) offS[d] = offS[d] * 0.98 + a[d];
    if (++offN < 12) return;
    int b = off;
    for (int d = 0; d < 3; d++) if (offS[d] > offS[b] * 1.1 + 0.5) b = d;
    if (b != off)
    {
        LOGI("BFI Presenter: frame warp with frame generation: the frame it is handed is %d older than the newest one recorded", b);
        off = b; count.Reset();
    }
}
// In AtPresent: the shown frame's strip (fr in COMMON), then what earlier ones say. The list's fence value comes after it.
static void Shown(ID3D12GraphicsCommandList *list, ID3D12Resource *fr, int K)
{
    const D3D12_RESOURCE_DESC d = fr->GetDesc();
    outW = (UINT)d.Width; outH = d.Height;
    Slot &s = f[k % kF];
    if (Want() && Copy(list, fr, D3D12_RESOURCE_STATE_COMMON, s)) { s.id = k; s.fence = g_gameFenceVal + 1; }
    const uint32_t done = capMkMap ? capMkMap[kMark] : 0;
    const uint32_t doneB = capMkMap ? capMkMap[kMarkB] : 0;
    if ((!done && !doneB) || !g_gameFence) return;
    for (int i = 0; i < kO; i++)
        if (done && o[i].pend && (int32_t)(done - (uint32_t)o[i].id) >= 0)
        {
            o[i].pend = false;
            fgm::Make(out[i], o[i].map, o[i].pitch, (int)o[i].w, (int)o[i].h, o[i].bpp, o[i].kind); out[i].id = o[i].id; nOut++;
        }
    for (int i = 0; i < kO; i++)
        if (doneB && g[i].pend && (int32_t)(doneB - (uint32_t)g[i].id) >= 0)
        {
            g[i].pend = false;
            fgm::Make(fin[i], g[i].map, g[i].pitch, (int)g[i].w, (int)g[i].h, g[i].bpp, g[i].kind); fin[i].id = g[i].id; nFin++;
            finT = Now();
            // 1.0.80 t10: which rendered frame it is, as the GPU noted it. The newest one recorded when it was handed over is that one or
            // the next, by a few milliseconds, and telling them apart by how alike the pictures are (t9) went wrong now and then: the
            // vectors were a rendered frame off for some seconds (Control Resonant)
            uint32_t n = 0;
            if (at) memcpy(&n, g[i].map + (size_t)g[i].pitch * g[i].h, 4);
            const int64_t d = (int64_t)(uint32_t)g[i].id - (int64_t)n;
            if (n && d >= 0 && d <= 2) { behind[d]++; off = (int)d; fin[i].id = g[i].id - (UINT64)d; }
            else
            {
                unknown++;
                if (fin[i].ok) Offset(fin[i]);
                if (fin[i].id > (UINT64)off) fin[i].id -= (UINT64)off; else fin[i].ok = false;
            }
        }
    const UINT64 fd = g_gameFence->GetCompletedValue();
    for (UINT64 j = k >= (UINT64)kF ? k - kF + 1 : 0; j < k; j++)
    {
        Slot &q = f[j % kF];
        if (!q.pend || q.id != j || q.fence > fd) continue;
        q.pend = false;
        fgm::Make(shown, q.map, q.pitch, (int)q.w, (int)q.h, q.bpp, q.kind);
        nShown++;
        if (!shown.ok) continue;
        const bool byFin = Now() - finT < 1.0;
        double b = 0.0, c = 0.0;
        const UINT64 N = fgm::Match(shown, byFin ? fin : out, kO, &b, &c);
        nClear++; sBest += b; sSecond += c;
        if (!N) continue;
        matched++;
        const bool was = count.on; const int moved0 = count.moved;
        count.Vote(K, j, N);
        static int said = 0;
        if ((!was || count.moved != moved0) && count.on && said++ < 100)
            LOGI("BFI Presenter: frame warp with frame generation: %s: shown frame %llu is rendered frame %llu itself (alike %.3f, the next %.3f)",
                 was ? "the order changed (a frame left out)" : "which shown frame is which is known now", (unsigned long long)j, (unsigned long long)N, b, c);
    }
}
// In AtPresent without frame generation: the shown frame's strip, taken for rendered frame N; then what the ones read back say.
static void ShownOne(ID3D12GraphicsCommandList *list, ID3D12Resource *fr, UINT64 N)
{
    if (!WantOne() || !N || !g_gameFence) return;
    const D3D12_RESOURCE_DESC d = fr->GetDesc();
    outW = (UINT)d.Width; outH = d.Height;
    k1++;
    Slot &s = f[k1 % kF];
    if (Copy(list, fr, D3D12_RESOURCE_STATE_COMMON, s)) { s.id = kOne + k1; s.fence = g_gameFenceVal + 1; ownN[k1 % kF] = N; }
    const uint32_t done = capMkMap ? capMkMap[kMark] : 0;
    if (!done) return;
    for (int i = 0; i < kO; i++)
        if (o[i].pend && (int32_t)(done - (uint32_t)o[i].id) >= 0)
        { o[i].pend = false; fgm::Make(out[i], o[i].map, o[i].pitch, (int)o[i].w, (int)o[i].h, o[i].bpp, o[i].kind); out[i].id = o[i].id; }
    const UINT64 fd = g_gameFence->GetCompletedValue();
    for (int i = 0; i < kF; i++)
    {
        Slot &q = f[i];
        if (!q.pend || q.id < kOne || q.id + 1 >= kOne + k1 || q.fence > fd) continue;   // (not this one, nor the one before: the output after may still be on its way)
        const bool chk = checkT >= 0.0;                  // t23: after a call dropped at once: is it that one the frame is of?
        const UINT64 oth = chk ? ownN[i] - 1 : ownN[i] + 1;
        const fgm::Strip &x = out[ownN[i] % kO], &y = out[oth % kO];
        q.pend = false;
        if (!x.ok || x.id != ownN[i] || !y.ok || y.id != oth) continue;
        fgm::Make(shown, q.map, q.pitch, (int)q.w, (int)q.h, q.bpp, q.kind);
        if (!shown.ok) continue;
        const int r = late.Add(fgm::Alike(shown, x), fgm::Alike(shown, y));
        if (!r) continue;
        if (chk)
        {
            checkT = -1.0;
            static int saidC = 0;
            if (r == 2 || saidC++ < 10)
                LOGI("BFI Presenter: frame warp, the game's own motion: the call left out %s (alike %.1f, the one before %.1f, over %d frames)", r == 2 ? "was the frame's after all -- put back, not done again" : "was right by the pictures", late.a, late.b, late.n);
            if (r == 2) { putBack = true; restBad = true; }
            late.Reset();
            for (Slot &z : f) z.pend = false;
            return;
        }
        static int said = 0;
        if (said++ < 20)
            LOGI("BFI Presenter: frame warp, the game's own motion: two upscaler calls wait at each Present; by the pictures the frames shown are %s (alike %.1f, the next %.1f, over %d frames)",
                 r == 2 ? "one newer than the vectors used for them -- one call left over, put right" : "the ones the vectors are for", late.a, late.b, late.n);
        dropOne = r == 2; late.need = r == 2 ? 6 : 12; late.Reset(); lateRestT = Now() + (r == 2 ? 1.0 : 10.0);
        for (Slot &z : f) z.pend = false;
        return;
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
    of++; if (known) knownN++; if (known && differs) other++;
    const double t = Now();
    if (t - logT < 10.0) return;
    static int logs = 0;
    if (logT > 0.0 && of > 60 && logs++ < 60)
        LOGI("BFI Presenter: frame warp with frame generation: last 10 s: %d of %d shown frames found to be a rendered one; which is which is %s, used for %d; "
             "going by time would have been wrong for %d of those; the order changed %d times in all. Read: %d shown, %d handed to frame generation (%d, %d, %d of them 0, 1, 2 behind, %d not known), %d of the upscaler's; "
             "alike %.3f, the next %.3f on average", matched, of, count.on ? "known" : "not known", knownN, other, count.moved, nShown, nFin, behind[0], behind[1], behind[2], unknown, nOut,
             nClear ? sBest / nClear : 0.0, nClear ? sSecond / nClear : 0.0);
    behind[0] = behind[1] = behind[2] = unknown = 0;
    logT = t; matched = other = of = knownN = nOut = nFin = nShown = nClear = 0; sBest = sSecond = 0.0;
}
static void Release()
{
    for (Slot &s : o) { SafeRelease(s.rb); s = Slot(); }
    for (Slot &s : f) { SafeRelease(s.rb); s = Slot(); }
    for (Slot &s : g) { SafeRelease(s.rb); s = Slot(); }
    for (fgm::Strip &s : out) s.ok = false;
    for (fgm::Strip &s : fin) s.ok = false;
    finT = 0.0;
    SafeRelease(at);
    count.Reset(); outW = outH = 0;
    late.Reset(); two = dropOne = false; lateRestT = 0.0; left.Reset(); putBack = restBad = false; checkT = -1.0;
}
}
