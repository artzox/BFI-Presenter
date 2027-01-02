// BFI Presenter -- frame capture (test, 1.0.79 t2; part of bfi_presenter.cpp, inside namespace gmo).
// Ctrl+Shift+G: 3 s later six game frames in a row are kept, each with the motion vectors and depth the game gave for it, and
// written to BFICapture_<date>_<time>_<n>.bfc beside the log, for tools/capture-test: any version of the frame warp shaders can
// then be run on the same frames, against the frame the game really drew next. Only the middle of the screen is kept
// (half the width, 60% of the height). Direct3D 12, with frame warp using the game's motion. 1.0.79 t25: with frame generation the
// pictures alone, as the game (or its frame generation) presents them after ReShade's effects: real and generated ones in turn.
// 1.0.80 t38: DX11 games too (Record11: staging textures, read on the game's thread once the GPU is done with them).
namespace fcap
{
constexpr int kN = 6;
struct Part { ID3D12Resource *rb = nullptr; D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp = {}; UINT x = 0, y = 0, w = 0, h = 0, bpp = 0; DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
              ID3D11Texture2D *st = nullptr; UINT sx = 0, sy = 0; std::vector<uint8_t> mem;   // DX11: the kept part's rows, w * bpp each
              bool Has() const { return rb || st || !mem.empty(); } };
struct Frame { Part pic, mv, dp, hb, ha; Entry e; GConsts gc; UINT W = 0, H = 0; float uv[4] = {}; UINT64 fence = 0; unsigned present = 0; double t = 0.0; std::string more; bool tex = false; };   // tex: hb, ha are the colour and the alpha of the game's own HUD texture
struct Job { Frame f[kN]; int n = 0; ID3D12Fence *fence = nullptr; std::string head; char base[MAX_PATH] = {}; bool moved = false; ID3D11Device *dev11 = nullptr; bool full11 = false; double t11 = 0.0; };
static std::atomic<double> dueT{0.0};                    // when the capture starts (0 = none asked for)
static std::atomic<bool> busy{false};
static std::atomic<double> movedT{0.0};                   // t9: moved flashes with frame generation wanted from then on
static Job *movedJob = nullptr;                          // the presenter's thread only
static Job *job = nullptr;                               // the game's present thread only
static double askedT = 0.0;

static void Ask()                                        // the hotkey (presenter thread)
{
    if (busy.load() || dueT.load() > 0.0) return;
    dueT = Now() + 3.0; g_capBusyT = Now() + 12.0;
    movedT = dueT.load();                                // 1.1.0 t81: always: what is put on the screen, beside the game's frames
    MessageBeep(MB_OK);
    LOGI("BFI Presenter: frame capture: starts in 3 s (Ctrl+Shift+G)");
}
static void Free(Job *j)
{
    if (!j) return;
    for (int i = 0; i < kN; i++) for (Part *p : { &j->f[i].pic, &j->f[i].mv, &j->f[i].dp, &j->f[i].hb, &j->f[i].ha }) { SafeRelease(p->rb); SafeRelease(p->st); }
    SafeRelease(j->fence); SafeRelease(j->dev11);
    delete j;
}
static UINT TexelBytes(DXGI_FORMAT f)
{
    switch (f)
    {
    case DXGI_FORMAT_R32G32B32A32_FLOAT: case DXGI_FORMAT_R32G32B32A32_TYPELESS: return 16;
    case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R16G16B16A16_TYPELESS: case DXGI_FORMAT_R16G16B16A16_UNORM: case DXGI_FORMAT_R16G16B16A16_SNORM:
    case DXGI_FORMAT_R32G32_FLOAT: case DXGI_FORMAT_R32G32_TYPELESS: return 8;
    case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R10G10B10A2_TYPELESS:
    case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_R8G8B8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_R16G16_FLOAT: case DXGI_FORMAT_R16G16_TYPELESS: case DXGI_FORMAT_R16G16_UNORM: case DXGI_FORMAT_R16G16_SNORM:
    case DXGI_FORMAT_R32_FLOAT: case DXGI_FORMAT_R32_TYPELESS: case DXGI_FORMAT_D32_FLOAT: return 4;
    case DXGI_FORMAT_R16_TYPELESS: case DXGI_FORMAT_R16_UNORM: case DXGI_FORMAT_R16_FLOAT: case DXGI_FORMAT_D16_UNORM: return 2;
    default: return 0;
    }
}
// The first plane of r (its copy state is the caller's) into a readback buffer of its own, whole: a depth texture can't be copied in part.
static bool Copy(ID3D12GraphicsCommandList *list, ID3D12Resource *r, Part &p)
{
    const D3D12_RESOURCE_DESC d = r->GetDesc();
    UINT64 total = 0;
    g_device->GetCopyableFootprints(&d, 0, 1, 0, &p.fp, nullptr, nullptr, &total);
    p.fmt = d.Format; p.bpp = TexelBytes(p.fp.Footprint.Format);
    if (!p.bpp || total == 0 || total == UINT64_MAX || d.SampleDesc.Count != 1) return false;
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC bd = {};
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = total; bd.Height = 1; bd.DepthOrArraySize = 1;
    bd.MipLevels = 1; bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(g_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&p.rb)))) { p.rb = nullptr; return false; }
    D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {};
    dst.pResource = p.rb; dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint = p.fp;
    src.pResource = r; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; src.SubresourceIndex = 0;
    list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    return true;
}
static void Rect(Part &p, const float *uv, const float *map)   // the texels of the kept part of the screen, by the vectors' or depth's map
{
    auto lim = [](float v, UINT m) { return (UINT)std::max(0.0f, std::min((float)m, v)); };
    const UINT fw = p.fp.Footprint.Width, fh = p.fp.Footprint.Height;
    p.x = lim(std::floor(uv[0] * map[0] + map[2]), fw); p.y = lim(std::floor(uv[1] * map[1] + map[3]), fh);
    p.w = lim(std::ceil(uv[2] * map[0] + map[2]), fw) - p.x; p.h = lim(std::ceil(uv[3] * map[1] + map[3]), fh) - p.y;
}
static bool PackPart(std::vector<uint8_t> &o, Part &p, const char *what, std::string &head, bool pic)
{
    uint8_t *m = nullptr;
    // the whole buffer (nullptr): row pitch * height is more than it holds where a row isn't a multiple of 256 bytes, and Map refused
    // that (t2, Hellraiser's 2564 wide depth)
    const bool mem = !p.mem.empty();                      // DX11: read already, only the kept part
    if (mem && p.mem.size() < (size_t)p.w * p.h * p.bpp) return false;
    const HRESULT hr = p.w && p.h && (mem || p.rb) ? (mem ? (m = p.mem.data(), S_OK) : p.rb->Map(0, nullptr, (void **)&m)) : E_INVALIDARG;
    if (FAILED(hr) || !m) { LOGW("BFI Presenter: frame capture: the %s can't be read (%u x %u of %u x %u, 0x%08lx)", what, p.w, p.h, p.fp.Footprint.Width, p.fp.Footprint.Height, (unsigned long)hr); return false; }
    const DXGI_FORMAT f = p.fp.Footprint.Format;
    const bool ten = p.bpp == 4 && pic && (f == DXGI_FORMAT_R10G10B10A2_UNORM || f == DXGI_FORMAT_R10G10B10A2_TYPELESS), eight = pic && p.bpp == 4 && !ten;
    const bool two32 = !pic && (f == DXGI_FORMAT_R32G32_FLOAT || f == DXGI_FORMAT_R32G32_TYPELESS || p.bpp == 16);
    const bool depth = what[0] == 'd', alpha = !strcmp(what, "hudalpha");
    const int ch = pic ? 3 : depth ? 1 : 2, by = (depth && p.bpp >= 4) || two32 ? 4 : 2;
    std::vector<uint32_t> v((size_t)p.w * p.h * ch);
    for (UINT y = 0; y < p.h; y++)
    {
        const uint8_t *row = mem ? m + (SIZE_T)y * p.w * p.bpp : m + (SIZE_T)(p.y + y) * p.fp.Footprint.RowPitch + (SIZE_T)p.x * p.bpp;
        uint32_t *q = &v[(size_t)y * p.w * ch];
        for (UINT x = 0; x < p.w; x++, row += p.bpp, q += ch)
        {
            if (ten) { uint32_t t; memcpy(&t, row, 4); q[0] = t & 1023u; q[1] = (t >> 10) & 1023u; q[2] = (t >> 20) & 1023u; }
            else if (alpha) { uint16_t t = row[3]; if (p.bpp >= 8) memcpy(&t, row + 6, 2); q[0] = q[1] = q[2] = t; }
            else if (eight) { q[0] = row[0]; q[1] = row[1]; q[2] = row[2]; }
            else for (int k = 0; k < ch; k++)
            {
                if (by == 4) memcpy(&q[k], row + 4 * k, 4);
                else { uint16_t t; memcpy(&t, row + 2 * k, 2); q[k] = t; }
            }
        }
    }
    const D3D12_RANGE none = { 0, 0 };
    if (!mem) p.rb->Unmap(0, &none);
    const size_t at = o.size();
    bfipack::Pack(o, v, p.w, p.h, ch, by, pic);
    char t[200];
    snprintf(t, sizeof(t), "%s=%u,%u,%u,%u,%d,%d,%d,%d,%zu,%zu,%u,%u\n", what, p.x, p.y, p.w, p.h, ch, by, (int)p.fmt, pic ? 1 : 0, at, o.size() - at,
             p.fp.Footprint.Width, p.fp.Footprint.Height);
    head += t;
    return true;
}
static DWORD WINAPI Write(void *arg)
{
    Job *j = (Job *)arg;
    const double t0 = Now();
    while (j->fence && j->fence->GetCompletedValue() < j->f[j->n - 1].fence && Now() - t0 < 10.0) Sleep(5);
    const UINT64 done = j->fence ? j->fence->GetCompletedValue() : j->f[j->n - 1].fence;   // DX11: read already
    int ok = 0; double mb = 0.0;
    if (done != UINT64_MAX && done >= j->f[j->n - 1].fence)
        for (int i = 0; i < j->n; i++)
        {
            Frame &f = j->f[i];
            std::string h = j->head;
            char t[700];
            snprintf(t, sizeof(t), "frame=%d,%d,%u,%.3f\nsize=%u,%u\nuv=%.9g,%.9g,%.9g,%.9g\nmvScale=%.9g,%.9g\nmvMap=%.9g,%.9g,%.9g,%.9g\ndMap=%.9g,%.9g,%.9g,%.9g\n"
                     "mvInvalid=%.9g\nflags=%u\ndilAhead=%.4g\nreset=%d\n", i, j->n, f.present, (f.t - j->f[0].t) * 1000.0, f.W, f.H, f.uv[0], f.uv[1], f.uv[2], f.uv[3],
                     f.gc.mvScale[0], f.gc.mvScale[1], f.gc.mvMap[0], f.gc.mvMap[1], f.gc.mvMap[2], f.gc.mvMap[3], f.gc.dMap[0], f.gc.dMap[1], f.gc.dMap[2], f.gc.dMap[3],
                     f.gc.mvInvalid, f.gc.flags, f.gc.dilAhead, f.e.reset ? 1 : 0);
            h += t; h += f.more;
            std::vector<uint8_t> o;
            if (!PackPart(o, f.pic, "picture", h, true) || (f.mv.Has() && !PackPart(o, f.mv, "vectors", h, false)) || (f.dp.Has() && !PackPart(o, f.dp, "depth", h, false)) ||
                (f.hb.Has() && !PackPart(o, f.hb, f.tex ? "hudtex" : "nohud", h, true)) || (f.ha.Has() && !PackPart(o, f.ha, f.tex ? "hudalpha" : "withhud", h, true))) break;
            char path[MAX_PATH];
            snprintf(path, sizeof(path), "%s_%d.bfc", j->base, i + 1);
            FILE *fp = fopen(path, "wb");
            if (!fp) { LOGW("BFI Presenter: frame capture: %s can't be made (error %lu)", path, GetLastError()); break; }
            char first[40]; snprintf(first, sizeof(first), "BFC1 %zu\n", h.size());
            const bool w = fwrite(first, 1, strlen(first), fp) == strlen(first) && fwrite(h.data(), 1, h.size(), fp) == h.size() && fwrite(o.data(), 1, o.size(), fp) == o.size();
            if (fclose(fp) != 0 || !w) break;
            ok++; mb += o.size() / 1048576.0;
        }
    g_capBusyT = Now();
    if (ok == j->n) { LOGI("BFI Presenter: frame capture: %d frames written, %.0f MB, %.1f s (%s_1.bfc ...)", ok, mb, Now() - t0, j->base); MessageBeep(MB_ICONASTERISK); }
    else { LOGW("BFI Presenter: frame capture: only %d of %d frames could be written (%s)", ok, j->n, j->base); MessageBeep(MB_ICONHAND); }
    const bool own = !j->moved;
    Free(j);
    if (own) busy = false;
    return 0;
}
static void GiveUp(const char *why)
{
    LOGW("BFI Presenter: frame capture: not made -- %s", why);
    MessageBeep(MB_ICONHAND);
    // copies already recorded may still run: kept until the game's queue is past them (Write does that), else freed at once
    if (job && job->n > 0 && !job->dev11) { if (HANDLE h = CreateThread(nullptr, 0, Write, job, 0, nullptr)) CloseHandle(h); else busy = false; }
    else { Free(job); busy = false; }
    job = nullptr; dueT = 0.0;
}
static bool Begin()                                      // the first frame: a new job
{
    if (!job)
    {
        job = new Job; busy = true;
        if (g_dx11.load()) { job->dev11 = g_dev11; job->dev11->AddRef(); }
        else { job->fence = g_gameFence; job->fence->AddRef(); }
        SYSTEMTIME lt; GetLocalTime(&lt);
        snprintf(job->base, sizeof(job->base), "%.*sBFICapture_%04u%02u%02u_%02u%02u%02u", (int)(strlen(g_logPath) - strlen("BFIPresenter_log.csv")), g_logPath,
                 lt.wYear, lt.wMonth, lt.wDay, lt.wHour, lt.wMinute, lt.wSecond);
        char t[400];
        snprintf(t, sizeof(t), "version=%s\napi=%d\nformat=%d\nfg=%d\nset=dilation %.2f,auto %d,contact %d,ease %.2f %d,ahead %.2f,edge %d,interpolation %d,halfway %d\n", BFI_ADDON_VERSION, g_dx11.load() ? 11 : 12, (int)StageFormat(),
                 (int)g_status.fgActive, DilateUsed(), g_shared.warpDilAuto, g_shared.warpContact, g_shared.warpEaseStr, (int)g_shared.warpEaseNoFg, g_shared.warpMax, g_shared.warpEdge, g_shared.warpInterp, g_shared.warpHalf);
        job->head = t;
    }
    if (g_dx11.load() ? job->dev11 != g_dev11 : job->fence != g_gameFence) { GiveUp("the game's device changed"); return false; }
    return true;
}
static void More(Frame &f, UINT64 id, int s, float warp, float lag)   // t9: what the frame was taken for
{
    const FgSlot k = FgSlotOf(s);
    char t[260];
    snprintf(t, sizeof(t), "game=%llu,%d\ntaken=%d,%llu,%d\nbytime=%llu,%d\nnewest=%llu\nmoved=%.4g,%.4g\n", (unsigned long long)id, s, k.by, (unsigned long long)k.N, k.sh,
             (unsigned long long)k.Nt, k.sht, (unsigned long long)k.newest, warp, lag);
    f.more = t;
}
static void Place(Frame &f)                              // FrameCaptureArea: a corner instead of the middle (HUD, what darkens the edges)
{
    const int a = g_shared.capArea;
    if (a == 1 || a == 3) f.pic.x = (f.W - f.pic.w) & ~1u; else if (a) f.pic.x = 0;
    if (a > 2) f.pic.y = 0; else if (a) f.pic.y = (f.H - f.pic.h) & ~1u;
}
static void Middle(Frame &f, UINT s)                     // the kept part of the picture
{
    const D3D12_RESOURCE_DESC d = g_stage[s]->GetDesc();
    f.t = Now(); f.W = (UINT)d.Width; f.H = d.Height;
    const UINT cw = std::min(std::max(64u, f.W / 2) & ~1u, f.W), chh = std::min(std::max(64u, f.H * 3 / 5) & ~1u, f.H);
    f.pic.x = (f.W - cw) / 2 & ~1u; f.pic.y = (f.H - chh) / 2 & ~1u; f.pic.w = cw; f.pic.h = chh; Place(f);
    f.uv[0] = (float)f.pic.x / f.W; f.uv[1] = (float)f.pic.y / f.H; f.uv[2] = (float)(f.pic.x + cw) / f.W; f.uv[3] = (float)(f.pic.y + chh) / f.H;
}
static void Finish()                                     // all frames kept: written by a thread of its own
{
    if (job->n < kN) return;
    Job *j = job; job = nullptr; dueT = 0.0;
    HANDLE h = CreateThread(nullptr, 0, Write, j, 0, nullptr);
    if (h) { SetThreadPriority(h, THREAD_PRIORITY_BELOW_NORMAL); CloseHandle(h); }
    else { LOGW("BFI Presenter: frame capture: its writer could not be started"); busy = false; }   // (its buffers stay: still being filled)
}
// 1.1.0 t81, DX12: the game's own HUD texture as captured last, the whole of it (as on DX11 since t75). In COMMON, lk not needed: the game's
// present thread makes it anew and lets it go.
static void HudTex(ID3D12GraphicsCommandList *list, Frame &f)
{
    if (!uiCap[0] || f.hb.rb) return;
    D3D12_RESOURCE_BARRIER b = Transition(uiCap[0], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
    list->ResourceBarrier(1, &b);
    const bool ok = Copy(list, uiCap[0], f.hb) && Copy(list, uiCap[0], f.ha);
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    list->ResourceBarrier(1, &b);
    const DXGI_FORMAT c = uiCap[0]->GetDesc().Format;
    if (!ok) { f.hb.w = f.ha.w = 0; SafeRelease(f.ha.rb); return; }   // (hb may be in the list: kept, not written)
    for (Part *q : { &f.hb, &f.ha }) { q->x = q->y = 0; q->w = q->fp.Footprint.Width; q->h = q->fp.Footprint.Height; }
    f.tex = true;
    char t[80]; snprintf(t, sizeof(t), "hudage=%.3f\nhudbgr=%d\n", Now() - uiCapT[0], c == DXGI_FORMAT_B8G8R8A8_UNORM || c == DXGI_FORMAT_B8G8R8A8_TYPELESS || c == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB); f.more += t;
}
// Every game Present, before anything else in AtPresent (the frame's copy s in COMMON): with frame generation the picture is kept
// here; without it, a capture asked for whose frames don't get as far as Record is given up.
static void Watch(ID3D12GraphicsCommandList *list, UINT s)
{
    const double due = dueT.load();
    if (due <= 0.0 || Now() < due) return;
    // (t81: and where nothing came from Record for a second: frame warp off or waiting, no motion from the game -- the pictures alone)
    if ((g_status.fgActive || Now() > due + 1.0) && list && s < kStage && g_stage[s] && g_gameFence && (!job || !job->f[0].mv.rb))
    {
        if (!Begin()) return;
        Frame &f = job->f[job->n];
        Middle(f, s);
        f.present = (unsigned)job->n;
        More(f, g_stageId[s], s, 0.0f, 0.0f);
        D3D12_RESOURCE_BARRIER b = Transition(g_stage[s], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->ResourceBarrier(1, &b);
        const bool ok = Copy(list, g_stage[s], f.pic);
        std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
        list->ResourceBarrier(1, &b);
        HudTex(list, f);
        f.fence = g_gameFenceVal + 1;                   // signalled right after this list
        job->n++;
        if (!ok) { GiveUp("a texture couldn't be read (its format or memory)"); return; }
        Finish();
        return;
    }
    if (Now() < due + 3.0) return;
    GiveUp("it needs frame warp on, using the game's own motion (DLSS or another upscaler running)");
}
// In AtPresent, with e's copies in COPY_DEST and the frame's in COMMON; the list's fence value comes after it.
// 1.0.80 t19: before, after: the HUD capture's two copies of this frame (or none), before in state bs, after in COMMON -- what the
// HUD mask and layer are made from.
static void Record(ID3D12GraphicsCommandList *list, UINT s, const Entry &e, const GConsts &gc, unsigned present, ID3D12Resource *before, UINT bs, ID3D12Resource *after)
{
    const double due = dueT.load();
    if (due <= 0.0 || Now() < due || g_status.fgActive || !g_gameFence) return;
    if (!Begin()) return;
    Frame &f = job->f[job->n];
    Middle(f, s);
    f.e = e; f.gc = gc; f.present = present;
    D3D12_RESOURCE_BARRIER b[3]; UINT n = 0;
    b[n++] = Transition(g_stage[s], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
    b[n++] = Transition(e.mv, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
    if (e.hasDepth) b[n++] = Transition(e.depth, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
    list->ResourceBarrier(n, b);
    const bool ok = Copy(list, g_stage[s], f.pic) && Copy(list, e.mv, f.mv) && (!e.hasDepth || Copy(list, e.depth, f.dp));
    for (UINT i = 0; i < n; i++) std::swap(b[i].Transition.StateBefore, b[i].Transition.StateAfter);
    list->ResourceBarrier(n, b);
    if (before && after)
    {
        n = 0;
        if (!(bs & D3D12_RESOURCE_STATE_COPY_SOURCE)) b[n++] = Transition(before, (D3D12_RESOURCE_STATES)bs, D3D12_RESOURCE_STATE_COPY_SOURCE);
        b[n++] = Transition(after, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->ResourceBarrier(n, b);
        const bool okh = Copy(list, before, f.hb) && Copy(list, after, f.ha);
        for (UINT i = 0; i < n; i++) std::swap(b[i].Transition.StateBefore, b[i].Transition.StateAfter);
        list->ResourceBarrier(n, b);
        for (Part *q : { &f.hb, &f.ha })
            if (q->rb) { if (okh) { const float map[4] = { (float)q->fp.Footprint.Width, (float)q->fp.Footprint.Height, 0.0f, 0.0f }; Rect(*q, f.uv, map); } }
        f.more = std::string("mask=") + ((gc.flags & 4u) ? "1" : "0") + "," + std::to_string(gc.hudMode) + "\n";
    }
    if (!(before && after)) HudTex(list, f);
    f.fence = g_gameFenceVal + 1;                       // signalled right after this list
    job->n++;
    if (!ok) { GiveUp("a texture couldn't be read (its format or memory)"); return; }
    Rect(f.mv, f.uv, gc.mvMap);
    if (f.dp.rb) Rect(f.dp, f.uv, gc.dMap);
    Finish();
}
// ---- DX11: the same frames from D3D11 textures. Each is copied into a staging texture (pictures and vectors only their kept part, depth
// whole: a depth format can't be copied in part), read at a later Present of the game -- its context isn't free-threaded -- and only once
// the GPU has finished it, then written as above.
static DXGI_FORMAT ReadAs(DXGI_FORMAT f)                  // depth: as the 32-bit float it is read as
{
    return f == DXGI_FORMAT_R24G8_TYPELESS || f == DXGI_FORMAT_R32G8X24_TYPELESS || f == DXGI_FORMAT_R32_TYPELESS ? DXGI_FORMAT_R32_FLOAT : f;
}
static bool Copy11(ID3D11DeviceContext *ctx, ID3D11Texture2D *src, Part &p, const float *uv, const float *map, bool whole)
{
    D3D11_TEXTURE2D_DESC d = {};
    src->GetDesc(&d);
    p.fp = {}; p.fp.Footprint.Width = d.Width; p.fp.Footprint.Height = d.Height; p.fp.Footprint.Format = d.Format; p.fmt = d.Format;
    if (map) Rect(p, uv, map);
    p.bpp = d.Format == DXGI_FORMAT_R24G8_TYPELESS ? 4 : d.Format == DXGI_FORMAT_R32G8X24_TYPELESS ? 8 : TexelBytes(d.Format);
    if (!p.bpp || d.SampleDesc.Count != 1 || !p.w || !p.h || p.x + p.w > d.Width || p.y + p.h > d.Height) return false;
    p.sx = whole ? p.x : 0; p.sy = whole ? p.y : 0;
    D3D11_TEXTURE2D_DESC t = {};
    t.Width = whole ? d.Width : p.w; t.Height = whole ? d.Height : p.h; t.MipLevels = 1; t.ArraySize = 1; t.Format = d.Format; t.SampleDesc.Count = 1;
    t.Usage = D3D11_USAGE_STAGING; t.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(g_dev11->CreateTexture2D(&t, nullptr, &p.st))) { p.st = nullptr; return false; }
    const D3D11_BOX box = { p.x, p.y, 0, p.x + p.w, p.y + p.h, 1 };
    ctx->CopySubresourceRegion(p.st, 0, 0, 0, 0, src, 0, whole ? nullptr : &box);
    return true;
}
// 1: read (its staging texture let go), 0: the GPU isn't there yet, -1: it can't be read
static int Read11(ID3D11DeviceContext *ctx, Part &p)
{
    if (!p.st) return 1;
    D3D11_MAPPED_SUBRESOURCE m = {};
    const HRESULT hr = ctx->Map(p.st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return 0;
    if (FAILED(hr) || !m.pData) return -1;
    const DXGI_FORMAT f = p.fmt;
    const UINT to = ReadAs(f) == DXGI_FORMAT_R32_FLOAT ? 4 : p.bpp;
    p.mem.resize((size_t)p.w * p.h * to);
    for (UINT y = 0; y < p.h; y++)
    {
        const uint8_t *a = (const uint8_t *)m.pData + (SIZE_T)(p.sy + y) * m.RowPitch + (SIZE_T)p.sx * p.bpp;
        uint8_t *b = &p.mem[(size_t)y * p.w * to];
        if (f == DXGI_FORMAT_R24G8_TYPELESS)
            for (UINT x = 0; x < p.w; x++) { uint32_t v; memcpy(&v, a + 4 * x, 4); const float z = (float)((double)(v & 0xFFFFFFu) / 16777215.0); memcpy(b + 4 * x, &z, 4); }
        else if (to != p.bpp) for (UINT x = 0; x < p.w; x++) memcpy(b + (size_t)to * x, a + (size_t)p.bpp * x, to);
        else memcpy(b, a, (size_t)p.w * to);
    }
    ctx->Unmap(p.st, 0);
    SafeRelease(p.st);
    p.bpp = to; p.fmt = p.fp.Footprint.Format = ReadAs(f);
    return 1;
}
// Every DX11 game Present, before anything else in AtPresent11.
static void Watch11()
{
    if (job && job->full11)
    {
        if (job->dev11 != g_dev11 || !g_ctx11) { GiveUp("the game's device changed"); return; }
        for (int i = 0, read = 0; i < job->n; i++)
            for (Part *p : { &job->f[i].pic, &job->f[i].mv, &job->f[i].dp, &job->f[i].hb, &job->f[i].ha })
            {
                if (!p->st) continue;
                const int ok = Read11(g_ctx11, *p);
                if (ok < 0 || (ok == 0 && Now() - job->t11 > 10.0)) { GiveUp("the copies can't be read back"); return; }
                if (ok == 0 || ++read >= 2) return;             // the rest at the next Present: a frame's time for two at most
            }
        SafeRelease(job->dev11);
        Finish();
        return;
    }
    const double due = dueT.load();
    if (due <= 0.0 || Now() < due + 3.0) return;
    GiveUp(g_status.fgActive ? "in a DX11 game it can't be made with frame generation on" : "it needs frame warp on, using the game's own motion (DLSS)");
}
// In AtPresent11, on the game's immediate context, before the HUD capture's copies (hudBefore, hudAfter: this frame's, or none) are used up.
static void Record11(ID3D11DeviceContext *ctx, ID3D11Texture2D *stage, UINT s, const Entry &e, const GConsts &gc, unsigned present, ID3D11Texture2D *hudBefore, ID3D11Texture2D *hudAfter, ID3D11Texture2D *hudTex, int hudHow)
{
    const double due = dueT.load();
    if (due <= 0.0 || Now() < due || g_status.fgActive || !stage || !g_dev11 || (job && job->full11)) return;
    if (!Begin()) return;
    Frame &f = job->f[job->n];
    Middle(f, s);
    f.e.reset = e.reset; f.gc = gc; f.present = present;
    bool ok = Copy11(ctx, stage, f.pic, f.uv, nullptr, false) && Copy11(ctx, e.mv11, f.mv, f.uv, gc.mvMap, false) &&
              (!e.hasDepth || Copy11(ctx, e.dp11, f.dp, f.uv, gc.dMap, true));
    if (ok && hudBefore && hudAfter)
    {
        D3D11_TEXTURE2D_DESC d = {};
        hudBefore->GetDesc(&d);
        const float map[4] = { (float)d.Width, (float)d.Height, 0.0f, 0.0f };
        ok = Copy11(ctx, hudBefore, f.hb, f.uv, map, false) && Copy11(ctx, hudAfter, f.ha, f.uv, map, false);
        f.more = "mask=0,0\n";
    }
    else if (ok && hudTex)                               // 1.1.0 t75: the game's own HUD texture, the whole of it
    {
        D3D11_TEXTURE2D_DESC d = {};
        hudTex->GetDesc(&d);
        const float map[4] = { (float)d.Width, (float)d.Height, 0.0f, 0.0f }, all[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
        ok = Copy11(ctx, hudTex, f.hb, all, map, false) && Copy11(ctx, hudTex, f.ha, all, map, false);
        f.tex = true;
        char t[40]; snprintf(t, sizeof(t), "hudhow=%d\n", hudHow); f.more = t;
    }
    job->n++;
    if (!ok) { GiveUp("a texture couldn't be read (its format or memory)"); return; }
    if (job->n >= kN) { job->full11 = true; job->t11 = Now(); }
}
// The presenter's thread, at the end of a moved flash's draw list (back in RENDER_TARGET; fence: g_presFence's value after it). With
// frame generation the frames above are the game's own; what frame warp makes of them, and what goes wrong in it, is here.
static void Moved(ID3D12GraphicsCommandList *list, ID3D12Resource *back, UINT64 fence, int slot, UINT64 id, float warp, float lag)
{
    const double due = movedT.load();
    if (due <= 0.0 || Now() < due) return;
    const bool over = Now() > due + 3.0;
    if (!movedJob && (over || !g_presFence)) { movedT = 0.0; return; }
    if (!movedJob)
    {
        movedJob = new Job; movedJob->moved = true;
        movedJob->fence = g_presFence; movedJob->fence->AddRef();
        SYSTEMTIME lt; GetLocalTime(&lt);
        snprintf(movedJob->base, sizeof(movedJob->base), "%.*sBFICapture_%04u%02u%02u_%02u%02u%02u_moved", (int)(strlen(g_logPath) - strlen("BFIPresenter_log.csv")), g_logPath,
                 lt.wYear, lt.wMonth, lt.wDay, lt.wHour, lt.wMinute, lt.wSecond);
        char t[200];
        snprintf(t, sizeof(t), "version=%s\nformat=%d\nfg=%d\nset=dilation %.2f,contact %d,ahead %.2f\n", BFI_ADDON_VERSION, (int)back->GetDesc().Format, g_status.fgActive ? 2 : 0, DilateUsed(), g_shared.warpContact, g_shared.warpMaxGameFg);
        movedJob->head = t;
    }
    bool ok = true;
    if (!over && movedJob->fence == g_presFence)
    {
        Frame &f = movedJob->f[movedJob->n];
        const D3D12_RESOURCE_DESC d = back->GetDesc();
        f.t = Now(); f.W = (UINT)d.Width; f.H = d.Height; f.present = (unsigned)movedJob->n; f.gc = GConsts();
        f.pic.w = f.W / 2 & ~1u; f.pic.h = f.H * 3 / 5 & ~1u; f.pic.x = (f.W - f.pic.w) / 2 & ~1u; f.pic.y = (f.H - f.pic.h) / 2 & ~1u; Place(f);
        f.uv[0] = (float)f.pic.x / f.W; f.uv[1] = (float)f.pic.y / f.H; f.uv[2] = (float)(f.pic.x + f.pic.w) / f.W; f.uv[3] = (float)(f.pic.y + f.pic.h) / f.H;
        More(f, id, slot, warp, lag);
        D3D12_RESOURCE_BARRIER b = Transition(back, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->ResourceBarrier(1, &b);
        ok = Copy(list, back, f.pic);
        std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
        list->ResourceBarrier(1, &b);
        f.fence = fence;
        if (ok) movedJob->n++;
    }
    if (ok && !over && movedJob->n < kN) return;
    Job *j = movedJob; movedJob = nullptr; movedT = 0.0;
    HANDLE h = j->n ? CreateThread(nullptr, 0, Write, j, 0, nullptr) : nullptr;
    if (h) { SetThreadPriority(h, THREAD_PRIORITY_BELOW_NORMAL); CloseHandle(h); }
}
} // namespace fcap
static void CaptureMoved(ID3D12GraphicsCommandList *list, ID3D12Resource *back, UINT64 fence, int slot, UINT64 id, float warp, float lag) { fcap::Moved(list, back, fence, slot, id, warp, lag); }
