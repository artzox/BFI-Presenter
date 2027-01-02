// BFI Presenter -- how far the camera moves with every game frame, and how far frame warp expected it to (1.0.80 t23; part of
// bfi_presenter.cpp, inside namespace gmo). While the timing log runs only: BFIPresenter_motion_<date>_<time>.csv, in pixels of the frame.
// A warped flash is right when the step after a frame is the one expected at it; with the flashes' own log that gives each one's miss.
namespace mlog
{
static const UINT kRows = 8;
struct Slot { ID3D12Resource *rb = nullptr; UINT64 size = 0, id = 0; bool pend = false, cut = false, prev = false, two = false; int kind = 0, wait = 0, left = 0; UINT64 call = 0; UINT W = 0, H = 0, w = 0, fw = 0, pitch = 0, fpitch = 0; float sx = 0, sy = 0, inv = 0; double t = 0; };
static Slot sl[kStage];
static FILE *file = nullptr;
static bool Want() { return g_logOn.load() || (HalfOn() && g_shared.warpHalfTurn); }
// 1.0.80 t34: the camera's step of the last frames (the middle of all vectors looked at), in pixels of a 4K picture, for Halfway.
static std::atomic<UINT64> camId[8] = {};
static std::atomic<float> camV[8] = {};
static void CamSet(UINT64 id, float v) { camV[id % 8] = v; camId[id % 8] = id; }
static float CamSpeed(UINT64 id)                         // the faster of this frame's and the one's before (or two, where it comes later)
{
    float v = 0.0f;
    for (UINT64 i = id > 2 ? id - 2 : 1; i <= id; i++) if (camId[i % 8].load() == i) v = std::max(v, camV[i % 8].load());
    return v;
}
static void Copy(ID3D12GraphicsCommandList *list, ID3D12Resource *dst, UINT64 at, UINT pitch, ID3D12Resource *src, DXGI_FORMAT f, UINT y, UINT w)
{
    D3D12_TEXTURE_COPY_LOCATION d = {}, q = {};
    d.pResource = dst; d.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; d.PlacedFootprint.Offset = at;
    d.PlacedFootprint.Footprint.Format = f; d.PlacedFootprint.Footprint.Width = w; d.PlacedFootprint.Footprint.Height = 1; d.PlacedFootprint.Footprint.Depth = 1; d.PlacedFootprint.Footprint.RowPitch = pitch;
    q.pResource = src; q.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    const D3D12_BOX b = { 0, y, 0, w, y + 1, 1 };
    list->CopyTextureRegion(&d, 0, 0, 0, &q, &b);
}
// After the motion pass, its target and the vectors in COPY_SOURCE: rows from the upper 60 % (hands and weapon are below).
static void Record(ID3D12GraphicsCommandList *list, UINT s, const Entry &e, ID3D12Resource *fl, float scale, bool prevOk)
{
    Slot &q = sl[s];
    const DXGI_FORMAT f = MvView(e.mvFmt);
    const int kind = f == DXGI_FORMAT_R16G16_FLOAT ? 4 : f == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : f == DXGI_FORMAT_R32G32_FLOAT ? 9 : 0;
    const UINT w = (UINT)e.mvMap[0], h = (UINT)e.mvMap[1], x = (UINT)std::max(0.0f, e.mvMap[2]), y = (UINT)std::max(0.0f, e.mvMap[3]);
    if (!kind || w < 64 || h < 64 || x + w > e.mvW || y + h > e.mvH) return;
    const UINT W = x + w, pitch = (W * (kind == 4 ? 4 : 8) + 255u) & ~255u, fpitch = (flowW * 8 + 255u) & ~255u, a = (pitch + 511u) & ~511u, fa = (fpitch + 511u) & ~511u;
    const UINT64 size = (UINT64)(a + fa) * kRows;
    if (!q.rb || q.size < size)
    {
        SafeRelease(q.rb); q.size = 0;                    // (this slot's last use is over: AtPresent)
        D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = size; bd.Height = 1; bd.DepthOrArraySize = 1;
        bd.MipLevels = 1; bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(g_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&q.rb)))) { q.rb = nullptr; return; }
        q.size = size;
    }
    for (UINT i = 0; i < kRows; i++)
    {
        const float v = 0.08f + 0.52f * (float)i / (float)(kRows - 1);
        Copy(list, q.rb, (UINT64)i * a, pitch, e.mv, f, y + (UINT)(v * (float)h), W);
        Copy(list, q.rb, (UINT64)kRows * a + (UINT64)i * fa, fpitch, fl, DXGI_FORMAT_R16G16B16A16_FLOAT, (UINT)(v * (float)flowH), flowW);
    }
    q.kind = kind; q.w = W; q.fw = flowW; q.pitch = a; q.fpitch = fa; q.cut = e.reset; q.prev = prevOk; q.two = fgs::two; q.wait = fgs::waitN; q.left = fgs::nLeft; q.call = fgs::tookN; q.inv = e.mvInvalid; q.t = Now(); q.id = 0; q.pend = true;
    { const D3D12_RESOURCE_DESC d = g_stage[s]->GetDesc(); q.W = (UINT)d.Width; q.H = d.Height; }
    q.sx = e.mvScale[0] * (float)g_shared.warpGameSign * g_shared.warpGameScale * scale * (float)q.W; q.sy = e.mvScale[1] * (float)g_shared.warpGameSign * g_shared.warpGameScale * scale * (float)q.H;
}
static float Half(uint16_t h)
{
    const int e = (h >> 10) & 31; const float m = (float)(h & 1023), g = (h & 0x8000) ? -1.0f : 1.0f;
    return e == 0 ? g * ldexpf(m, -24) : e == 31 ? 1e9f : g * ldexpf(1024.0f + m, e - 25);
}
static float Mid(std::vector<float> &v) { if (v.empty()) return 0.0f; std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end()); return v[v.size() / 2]; }
// What this slot's last use left (the GPU is done with it).
static void Harvest(UINT s)
{
    if (!Want() && file) { fclose(file); file = nullptr; }
    Slot &q = sl[s];
    if (!Want() && q.rb) { SafeRelease(q.rb); q = Slot(); }
    if (!q.pend) return;
    q.pend = false;
    if (!g_logOn.load()) { if (file) { fclose(file); file = nullptr; } return; }
    const uint8_t *p = nullptr; D3D12_RANGE rr = { 0, (SIZE_T)q.size }, none = { 0, 0 };
    if (FAILED(q.rb->Map(0, &rr, (void **)&p)) || !p) return;
    static std::vector<float> a, b, c, d; a.clear(); b.clear(); c.clear(); d.clear();
    for (UINT i = 0; i < kRows; i++)
    {
        const uint8_t *r = p + (size_t)i * q.pitch, *f = p + (size_t)kRows * q.pitch + (size_t)i * q.fpitch;
        for (UINT x = 4; x < q.w; x += 16)
        {
            float u, v;
            if (q.kind == 9) { u = ((const float *)r)[2 * x]; v = ((const float *)r)[2 * x + 1]; }
            else { const uint16_t *t = (const uint16_t *)(r + (size_t)x * q.kind); u = Half(t[0]); v = Half(t[1]); }
            if (!(fabsf(u) < 1e5f) || !(fabsf(v) < 1e5f) || u == q.inv || v == q.inv) continue;
            a.push_back(-u * q.sx); b.push_back(-v * q.sy);     // (the vectors point back, to where a thing was)
        }
        for (UINT x = 4; x < q.fw; x += 8)
        {
            const uint16_t *t = (const uint16_t *)(f + (size_t)x * 8);
            const float z = Half(t[2]), n = Half(t[3]);
            if (!(z >= 0.5f) || n < -0.5f) continue;       // no vector, or the HUD
            c.push_back(Half(t[0]) * (float)q.W); d.push_back(Half(t[1]) * (float)q.H);
        }
    }
    q.rb->Unmap(0, &none);
    if (!file)
    {
        char path[MAX_PATH]; SYSTEMTIME lt; GetLocalTime(&lt);
        snprintf(path, sizeof(path), "%.*sBFIPresenter_motion_%04u%02u%02u_%02u%02u%02u.csv", (int)(strlen(g_logPath) - strlen("BFIPresenter_log.csv")), g_logPath,
                 lt.wYear, lt.wMonth, lt.wDay, lt.wHour, lt.wMinute, lt.wSecond);
        file = fopen(path, "w");
        if (!file) return;
        fprintf(file, "time_ms,frame_id,step_x,step_y,expected_x,expected_y,points,cut,prev,two_waiting,waiting,call,left_out\n");
    }
    const int n = (int)a.size();
    fprintf(file, "%.3f,%llu,%.2f,%.2f,%.2f,%.2f,%d,%d,%d,%d,%d,%llu,%d\n", q.t * 1000.0, (unsigned long long)q.id, Mid(a), Mid(b), Mid(c), Mid(d), n, q.cut, q.prev, q.two, q.wait, (unsigned long long)q.call, q.left);
    static int k = 0; if (++k % 60 == 0) fflush(file);
}
// The presenter's thread, when it picks this frame for the first time (drawn by then, and the slot not written again while it is shown).
static void Cam(UINT s, UINT64 id)
{
    if (s >= kStage) return;
    const Slot &q = sl[s];
    if (!q.pend || q.id != id || !q.rb || q.cut || camId[id % 8].load() == id) return;
    const uint8_t *p = nullptr; D3D12_RANGE rr = { 0, (SIZE_T)q.pitch * kRows }, none = { 0, 0 };
    if (FAILED(q.rb->Map(0, &rr, (void **)&p)) || !p) return;
    static std::vector<float> a, b; a.clear(); b.clear();
    const UINT step = std::max(16u, q.w / 80u);
    for (UINT i = 0; i < kRows; i++)
    {
        const uint8_t *r = p + (size_t)i * q.pitch;
        for (UINT x = 4; x < q.w; x += step)
        {
            float u, v;
            if (q.kind == 9) { u = ((const float *)r)[2 * x]; v = ((const float *)r)[2 * x + 1]; }
            else { const uint16_t *t = (const uint16_t *)(r + (size_t)x * q.kind); u = Half(t[0]); v = Half(t[1]); }
            if (!(fabsf(u) < 1e5f) || !(fabsf(v) < 1e5f) || u == q.inv || v == q.inv) continue;
            a.push_back(u * q.sx); b.push_back(v * q.sy);
        }
    }
    q.rb->Unmap(0, &none);
    if (a.size() < 64 || !q.W || !q.H) return;
    CamSet(id, hypotf(Mid(a) * 3840.0f / (float)q.W, Mid(b) * 2160.0f / (float)q.H));
}
// DX11: from the motion texture, copied on the game's context and read one or two frames later without waiting.
static ID3D11Texture2D *st11[3] = {};
static UINT st11W = 0; static UINT64 st11Id[3] = {}; static bool st11Pend[3] = {};
static void Cam11(ID3D11DeviceContext *ctx, ID3D11Texture2D *fl, UINT64 id, bool cut)
{
    if (!HalfOn() || !g_shared.warpHalfTurn || !fl) return;
    if (st11W != flowW) { for (int i = 0; i < 3; i++) { SafeRelease(st11[i]); st11Pend[i] = false; } st11W = flowW; }
    for (int i = 0; i < 3; i++)
    {
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (!st11Pend[i] || FAILED(ctx->Map(st11[i], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) continue;
        static std::vector<float> a, b; a.clear(); b.clear();
        for (UINT y = 0; y < kRows; y++)
            for (UINT x = 4; x < st11W; x += std::max(8u, st11W / 80u))
            {
                const uint16_t *t = (const uint16_t *)((const uint8_t *)m.pData + (size_t)y * m.RowPitch + (size_t)x * 8);
                if (!(Half(t[2]) >= 0.5f) || Half(t[3]) < -0.5f) continue;      // no vector, or the HUD
                a.push_back(Half(t[0])); b.push_back(Half(t[1]));
            }
        ctx->Unmap(st11[i], 0);
        st11Pend[i] = false;
        if (a.size() >= 64) CamSet(st11Id[i], hypotf(Mid(a) * 3840.0f, Mid(b) * 2160.0f));
    }
    int k = -1;
    for (int i = 0; i < 3 && k < 0; i++) if (!st11Pend[i]) k = i;
    if (k < 0 || cut) return;
    if (!st11[k])
    {
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = flowW; d.Height = kRows; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(g_dev11->CreateTexture2D(&d, nullptr, &st11[k]))) { st11[k] = nullptr; return; }
    }
    for (UINT i = 0; i < kRows; i++)
    {
        const UINT y = (UINT)((0.08f + 0.52f * (float)i / (float)(kRows - 1)) * (float)flowH);
        const D3D11_BOX b = { 0, y, 0, flowW, y + 1, 1 };
        ctx->CopySubresourceRegion(st11[k], 0, 0, i, 0, fl, 0, &b);
    }
    st11Id[k] = id; st11Pend[k] = true;
}
static void Id(UINT s, UINT64 id) { if (s < kStage) sl[s].id = id; }
static void Release() { for (int i = 0; i < 3; i++) { SafeRelease(st11[i]); st11Pend[i] = false; } st11W = 0; for (Slot &q : sl) { SafeRelease(q.rb); q = Slot(); } if (file) { fclose(file); file = nullptr; } }
}
