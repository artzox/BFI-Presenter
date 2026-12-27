// BFI Presenter -- frame capture (test, 1.0.79 t2; part of bfi_presenter.cpp, inside namespace gmo).
// Ctrl+Shift+G: 3 s later six game frames in a row are kept, each with the motion vectors and depth the game gave for it, and
// written to BFICapture_<date>_<time>_<n>.bfc beside the log, for tools/capture-test: any version of the frame warp shaders can
// then be run on the same frames, against the frame the game really drew next. Only the middle of the screen is kept
// (half the width, 60% of the height). Direct3D 12, with frame warp using the game's motion. 1.0.79 t25: with frame generation the
// pictures alone, as the game (or its frame generation) presents them after ReShade's effects: real and generated ones in turn.
namespace fcap
{
constexpr int kN = 6;
struct Part { ID3D12Resource *rb = nullptr; D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp = {}; UINT x = 0, y = 0, w = 0, h = 0, bpp = 0; DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN; };
struct Frame { Part pic, mv, dp, hb, ha; Entry e; GConsts gc; UINT W = 0, H = 0; float uv[4] = {}; UINT64 fence = 0; unsigned present = 0; double t = 0.0; std::string more; };
struct Job { Frame f[kN]; int n = 0; ID3D12Fence *fence = nullptr; std::string head; char base[MAX_PATH] = {}; bool moved = false; };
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
    movedT = g_status.fgActive ? dueT.load() : 0.0;
    MessageBeep(MB_OK);
    LOGI("BFI Presenter: frame capture: starts in 3 s (Ctrl+Shift+G)");
}
static void Free(Job *j)
{
    if (!j) return;
    for (int i = 0; i < kN; i++) { SafeRelease(j->f[i].pic.rb); SafeRelease(j->f[i].mv.rb); SafeRelease(j->f[i].dp.rb); SafeRelease(j->f[i].hb.rb); SafeRelease(j->f[i].ha.rb); }
    SafeRelease(j->fence);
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
    const HRESULT hr = p.w && p.h ? p.rb->Map(0, nullptr, (void **)&m) : E_INVALIDARG;
    if (FAILED(hr) || !m) { LOGW("BFI Presenter: frame capture: the %s can't be read (%u x %u of %u x %u, 0x%08lx)", what, p.w, p.h, p.fp.Footprint.Width, p.fp.Footprint.Height, (unsigned long)hr); return false; }
    const DXGI_FORMAT f = p.fp.Footprint.Format;
    const bool ten = p.bpp == 4 && pic && (f == DXGI_FORMAT_R10G10B10A2_UNORM || f == DXGI_FORMAT_R10G10B10A2_TYPELESS), eight = pic && p.bpp == 4 && !ten;
    const bool two32 = !pic && (f == DXGI_FORMAT_R32G32_FLOAT || f == DXGI_FORMAT_R32G32_TYPELESS || p.bpp == 16);
    const bool depth = what[0] == 'd';
    const int ch = pic ? 3 : depth ? 1 : 2, by = (depth && p.bpp >= 4) || two32 ? 4 : 2;
    std::vector<uint32_t> v((size_t)p.w * p.h * ch);
    for (UINT y = 0; y < p.h; y++)
    {
        const uint8_t *row = m + (SIZE_T)(p.y + y) * p.fp.Footprint.RowPitch + (SIZE_T)p.x * p.bpp;
        uint32_t *q = &v[(size_t)y * p.w * ch];
        for (UINT x = 0; x < p.w; x++, row += p.bpp, q += ch)
        {
            if (ten) { uint32_t t; memcpy(&t, row, 4); q[0] = t & 1023u; q[1] = (t >> 10) & 1023u; q[2] = (t >> 20) & 1023u; }
            else if (eight) { q[0] = row[0]; q[1] = row[1]; q[2] = row[2]; }
            else for (int k = 0; k < ch; k++)
            {
                if (by == 4) memcpy(&q[k], row + 4 * k, 4);
                else { uint16_t t; memcpy(&t, row + 2 * k, 2); q[k] = t; }
            }
        }
    }
    const D3D12_RANGE none = { 0, 0 };
    p.rb->Unmap(0, &none);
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
    while (j->fence->GetCompletedValue() < j->f[j->n - 1].fence && Now() - t0 < 10.0) Sleep(5);
    const UINT64 done = j->fence->GetCompletedValue();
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
            if (!PackPart(o, f.pic, "picture", h, true) || (f.mv.rb && !PackPart(o, f.mv, "vectors", h, false)) || (f.dp.rb && !PackPart(o, f.dp, "depth", h, false)) ||
                (f.hb.rb && !PackPart(o, f.hb, "nohud", h, true)) || (f.ha.rb && !PackPart(o, f.ha, "withhud", h, true))) break;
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
    if (job && job->n > 0) { if (HANDLE h = CreateThread(nullptr, 0, Write, job, 0, nullptr)) CloseHandle(h); else busy = false; }
    else { Free(job); busy = false; }
    job = nullptr; dueT = 0.0;
}
static bool Begin()                                      // the first frame: a new job
{
    if (!job)
    {
        job = new Job; busy = true;
        job->fence = g_gameFence; job->fence->AddRef();
        SYSTEMTIME lt; GetLocalTime(&lt);
        snprintf(job->base, sizeof(job->base), "%.*sBFICapture_%04u%02u%02u_%02u%02u%02u", (int)(strlen(g_logPath) - strlen("BFIPresenter_log.csv")), g_logPath,
                 lt.wYear, lt.wMonth, lt.wDay, lt.wHour, lt.wMinute, lt.wSecond);
        char t[400];
        snprintf(t, sizeof(t), "version=%s\nformat=%d\nfg=%d\nset=dilation %.2f,auto %d,contact %d,ease %.2f %d,ahead %.2f,edge %d,interpolation %d\n", BFI_ADDON_VERSION, (int)StageFormat(),
                 (int)g_status.fgActive, DilateUsed(), g_shared.warpDilAuto, g_shared.warpContact, g_shared.warpEaseStr, (int)g_shared.warpEaseNoFg, g_shared.warpMax, g_shared.warpEdge, g_shared.warpInterp);
        job->head = t;
    }
    if (job->fence != g_gameFence) { GiveUp("the game's device changed"); return false; }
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
static void Middle(Frame &f, UINT s)                     // the kept part of the picture
{
    const D3D12_RESOURCE_DESC d = g_stage[s]->GetDesc();
    f.t = Now(); f.W = (UINT)d.Width; f.H = d.Height;
    const UINT cw = std::min(std::max(64u, f.W / 2) & ~1u, f.W), chh = std::min(std::max(64u, f.H * 3 / 5) & ~1u, f.H);
    f.pic.x = (f.W - cw) / 2 & ~1u; f.pic.y = (f.H - chh) / 2 & ~1u; f.pic.w = cw; f.pic.h = chh;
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
// Every game Present, before anything else in AtPresent (the frame's copy s in COMMON): with frame generation the picture is kept
// here; without it, a capture asked for whose frames don't get as far as Record is given up.
static void Watch(ID3D12GraphicsCommandList *list, UINT s)
{
    const double due = dueT.load();
    if (due <= 0.0 || Now() < due) return;
    if (g_status.fgActive && list && s < kStage && g_stage[s] && g_gameFence && (!job || !job->f[0].mv.rb))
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
    f.fence = g_gameFenceVal + 1;                       // signalled right after this list
    job->n++;
    if (!ok) { GiveUp("a texture couldn't be read (its format or memory)"); return; }
    Rect(f.mv, f.uv, gc.mvMap);
    if (f.dp.rb) Rect(f.dp, f.uv, gc.dMap);
    Finish();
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
        snprintf(t, sizeof(t), "version=%s\nformat=%d\nfg=2\nset=dilation %.2f,contact %d,ahead %.2f\n", BFI_ADDON_VERSION, (int)back->GetDesc().Format, DilateUsed(), g_shared.warpContact, g_shared.warpMaxGameFg);
        movedJob->head = t;
    }
    bool ok = true;
    if (!over && movedJob->fence == g_presFence)
    {
        Frame &f = movedJob->f[movedJob->n];
        const D3D12_RESOURCE_DESC d = back->GetDesc();
        f.t = Now(); f.W = (UINT)d.Width; f.H = d.Height; f.present = (unsigned)movedJob->n; f.gc = GConsts();
        f.pic.w = f.W / 2 & ~1u; f.pic.h = f.H * 3 / 5 & ~1u; f.pic.x = (f.W - f.pic.w) / 2 & ~1u; f.pic.y = (f.H - f.pic.h) / 2 & ~1u;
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
