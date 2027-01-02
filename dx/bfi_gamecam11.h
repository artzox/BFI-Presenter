// dx/bfi_gamecam11.h -- included in bfi_presenter.cpp: motion vectors for a game that has none (test, 1.0.80 t61; FrameWarpGameCamera).
// Assassin's Creed Unity (DX11) has no upscaler to take vectors from. What stands still in the world moves on the screen by the camera alone,
// so the game's depth and its camera in this frame and the one before give the exact vector of each of its pixels (people, and what else moves
// by itself, aside). Made at the Present and handed on as a DX11 game's DLSS vectors are (gmo::Feed11).
//   The camera: a constant buffer of 608 bytes, rows of four floats: 0 the eye, 1 where it looks, 6-9 the view matrix, 10-13 the projection.
//   Its layout, and that the full-screen passes at the end of the frame have it as pixel constants 2, are from TheWeaklessOne's ac-unity-dlss
//   (MIT), which gives DLSS its vectors this way. The code here is our own.
//   The depth: the texture as large as the screen that is drawn to as depth most often in a frame.
#ifdef _WIN64
namespace gcam
{
using namespace reshade::api;
static const uint32_t kBytes = 608;
struct Cam { double view[4][4], proj[4][4]; float eye[3], dir[3]; float jx, jy; };
static bool fits = false;                                // this game is one of them
static std::mutex lk;                                    // the four below
static std::unordered_map<uint64_t, Cam> cams;           // the latest camera written to each buffer
static uint64_t bound = 0;                               // pixel constants 2 on the immediate context
static Cam   cur; static bool have = false;              // the camera last used that way in this frame
static int   writes = 0, uses = 0;
struct Depth { std::atomic<uint64_t> res{0}; std::atomic<uint32_t> n{0}; };
static Depth depths[8], kinds[8];                       // kinds: the picture drawn with that depth, whose alpha tells people (and what else moves by itself) apart
static std::atomic<UINT> scrW{0}, scrH{0};
struct Slot { uint64_t res; float *p; };
static thread_local Slot maps[8] = {};

static bool Parse(const float *f, Cam &c)                // (f may be memory the graphics card reads: the tell-tale ones first)
{
    const float *p = f + 40;
    if (p[14] != -1.0f || p[15] != 0.0f || !(p[0] > 0.0f)) return false;
    const float aspect = p[5] / p[0], want = scrH ? (float)scrW / (float)scrH : 0.0f;
    if (!(want > 0.0f) || !(aspect > want * 0.95f && aspect < want * 1.45f)) return false;   // (its cutscenes are letterboxed)
    float r[56]; memcpy(r, f, sizeof(r));
    for (float v : r) if (!(fabsf(v) < 1e8f)) return false;
    for (int i = 0; i < 4; i++) for (int k = 0; k < 4; k++) { c.view[i][k] = r[24 + 4 * i + k]; c.proj[i][k] = r[40 + 4 * i + k]; }
    c.jx = r[42]; c.jy = r[46]; c.proj[0][2] = c.proj[1][2] = 0.0;   // without its anti-aliasing's step aside
    memcpy(c.eye, r, 12); memcpy(c.dir, r + 4, 12);
    return true;
}
static void Written(uint64_t res, const float *f)
{
    Cam c;
    const bool ok = Parse(f, c);
    std::lock_guard<std::mutex> l(lk);
    if (!ok) { cams.erase(res); return; }
    writes++;
    if (cams.size() > 512) cams.clear();
    cams[res] = c;
    if (res == bound) { cur = c; have = true; uses++; }
}
// Asked of DX11 itself. ReShade's calls that return a structure (get_resource_desc, get_resource_from_view) can't be used from here: ReShade is
// built with MSVC, this with GCC, and they disagree on where a member function's result goes -- it was written over ReShade's device (t61, t62).
static bool Mine(resource r)
{
    auto *res = (ID3D11Resource *)r.handle;
    D3D11_RESOURCE_DIMENSION t = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    if (res) res->GetType(&t);
    if (t != D3D11_RESOURCE_DIMENSION_BUFFER) return false;
    D3D11_BUFFER_DESC d = {};
    ((ID3D11Buffer *)res)->GetDesc(&d);
    return d.ByteWidth == kBytes;
}
static bool Working() { return g_dx11.load(std::memory_order_relaxed) && g_active.load(std::memory_order_relaxed) && g_shared.frameWarp && g_shared.warpGame && g_shared.gameCam; }
static void on_map(device *, resource r, uint64_t off, uint64_t, map_access access, void **data)
{
    if (access == map_access::read_only || off != 0 || !data || !*data || !Working() || !Mine(r)) return;
    for (Slot &s : maps) if (s.res == 0 || s.res == r.handle) { s = { r.handle, (float *)*data }; return; }
}
static void on_unmap(device *, resource r)
{
    for (Slot &s : maps) if (s.res == r.handle && s.res) { float *p = s.p; s = {}; if (p) Written(r.handle, p); return; }
}
static bool on_update(device *, const void *data, resource r, uint64_t off, uint64_t size)
{
    if (off == 0 && size >= kBytes && data && Working() && Mine(r)) Written(r.handle, (const float *)data);
    return false;
}
static bool Immediate(command_list *cmd)
{
    auto *c = (ID3D11DeviceContext *)cmd->get_native();
    return c && c->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE;
}
static void on_push(command_list *cmd, shader_stage stages, pipeline_layout, uint32_t, const descriptor_table_update &u)
{
    if (u.type != descriptor_type::constant_buffer || (stages & shader_stage::pixel) == 0 || u.binding > 2 || u.binding + u.count <= 2 || !Working() || !Immediate(cmd)) return;
    const uint64_t b = ((const buffer_range *)u.descriptors)[2 - u.binding].buffer.handle;
    std::lock_guard<std::mutex> l(lk);
    bound = b;
    auto it = cams.find(b);
    if (it != cams.end()) { cur = it->second; have = true; uses++; }
}
static void Count(Depth *t, uint64_t r)
{
    for (int i = 0; i < 8; i++) if (t[i].res.load(std::memory_order_relaxed) == r) { t[i].n.fetch_add(1, std::memory_order_relaxed); return; }
    for (int i = 0; i < 8; i++) { uint64_t none = 0; if (t[i].res.compare_exchange_strong(none, r)) { t[i].n.fetch_add(1, std::memory_order_relaxed); return; } }
}
static bool Full(ID3D11Resource *res, D3D11_TEXTURE2D_DESC &d)   // a texture as large as the screen
{
    D3D11_RESOURCE_DIMENSION t = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    res->GetType(&t);
    if (t != D3D11_RESOURCE_DIMENSION_TEXTURE2D) return false;
    ((ID3D11Texture2D *)res)->GetDesc(&d);
    return d.Width == scrW && d.Height == scrH && d.SampleDesc.Count == 1;
}
static void on_targets(command_list *, uint32_t count, const resource_view *rtvs, resource_view dsv)
{
    if (!dsv.handle || !Working()) return;
    ID3D11Resource *res = nullptr;
    ((ID3D11View *)dsv.handle)->GetResource(&res);
    if (!res) return;
    res->Release();                                       // (the view holds it)
    D3D11_TEXTURE2D_DESC d = {};
    if (!Full(res, d)) return;
    Count(depths, (uint64_t)res);
    if (!count || !rtvs || !rtvs[0].handle) return;
    ID3D11Resource *c = nullptr;
    ((ID3D11View *)rtvs[0].handle)->GetResource(&c);
    if (!c) return;
    c->Release();
    if (Full(c, d) && (d.Format == DXGI_FORMAT_R10G10B10A2_UNORM || d.Format == DXGI_FORMAT_R10G10B10A2_TYPELESS)) Count(kinds, (uint64_t)c);
}
static void Register(bool on)
{
    if (on)
    {
        char p[MAX_PATH] = ""; GetModuleFileNameA(nullptr, p, MAX_PATH);
        const char *n = strrchr(p, '\\');
        fits = n && _stricmp(n + 1, "ACU.exe") == 0;
    }
    if (!fits) return;
#define GCAM_EV(e, f) do { if (on) reshade::register_event<reshade::addon_event::e>(f); else reshade::unregister_event<reshade::addon_event::e>(f); } while (0)
    GCAM_EV(map_buffer_region, on_map); GCAM_EV(unmap_buffer_region, on_unmap); GCAM_EV(update_buffer_region, on_update);
    GCAM_EV(push_descriptors, on_push); GCAM_EV(bind_render_targets_and_depth_stencil, on_targets);
#undef GCAM_EV
}

static void Mul(const double a[4][4], const double b[4][4], double o[4][4])
{
    double r[4][4];
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) { r[i][j] = 0.0; for (int k = 0; k < 4; k++) r[i][j] += a[i][k] * b[k][j]; }
    memcpy(o, r, sizeof(r));
}
static bool Inv(const double m[4][4], double o[4][4])
{
    double a[4][8];
    for (int i = 0; i < 4; i++) for (int j = 0; j < 8; j++) a[i][j] = j < 4 ? m[i][j] : (j - 4 == i ? 1.0 : 0.0);
    for (int c = 0; c < 4; c++)
    {
        int p = c;
        for (int r = c + 1; r < 4; r++) if (fabs(a[r][c]) > fabs(a[p][c])) p = r;
        if (fabs(a[p][c]) < 1e-14) return false;
        for (int j = 0; j < 8; j++) std::swap(a[p][j], a[c][j]);
        const double d = a[c][c];
        for (int j = 0; j < 8; j++) a[c][j] /= d;
        for (int r = 0; r < 4; r++) if (r != c) { const double f = a[r][c]; for (int j = 0; j < 8; j++) a[r][j] -= f * a[c][j]; }
    }
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) o[i][j] = a[i][j + 4];
    return true;
}
// From this frame's place on the screen (x, y in -1..1, the depth as in the depth texture) to where it was: a matrix for the shader.
static bool Reproject(const Cam &now, const Cam &was, double m[4][4])
{
    // about the eye: the world's coordinates are thousands of metres and the matrices single precision
    double iv[4][4], ip[4][4], a[4][4];
    if (!Inv(now.view, iv) || !Inv(now.proj, ip)) return false;
    Mul(iv, ip, a); Mul(was.view, a, a); Mul(was.proj, a, m);
    return true;
}

// On its own, not in kWarpShader: there its constants made the compiler give seven of frame warp's shaders a second constant buffer, which the
// presenter's root signature hasn't -- NVIDIA's driver refused them and frame warp was gone (t61).
static const char kCamShader[] = R"HLSL(
// 1.0.80 t61, test (dx/bfi_gamecam11.h): the vectors of what stands still in the world, from the game's depth and its camera now and one frame
// before: how far each place was then from where it is now (uv), as an upscaler's vectors.
Texture2D<float> gDepth : register(t6);
Texture2D<float4> gKind : register(t7);                  // alpha over a quarter: people and what they wear and carry
cbuffer GameCam : register(b3) { row_major float4x4 camTo; float4 camSize; };
float2 PSGameCam(float4 pos : SV_Position) : SV_Target
{
    const float2 p = min(floor(pos.xy) * 2.0, camSize.xy - 1.0), uv = (p + 0.5) / camSize.xy;
    float2 own = float2(0.0, 0.0);
    [branch] if (camSize.z > 0.5)
    {
        float a = 0.0;
        [unroll] for (int i = 0; i < 4; i++) a = max(a, gKind.Load(int3(int2(p) + int2(i & 1, i >> 1), 0)).a);
        if (a > 0.25) own = camSize.ww;                    // moves by itself: marked by this much more (gcam::kNone)
    }
    const float4 q = mul(camTo, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, gDepth.Load(int3(int2(p), 0)), 1.0));
    if (!(q.w > 1e-6)) return own;                        // behind the camera then
    return float2(q.x / q.w * 0.5 + 0.5, 0.5 - q.y / q.w * 0.5) - uv + own;
}
)HLSL";
static ID3D11PixelShader *ps = nullptr; static ID3D11Buffer *cb = nullptr;
static ID3D11Texture2D *mvTex = nullptr; static ID3D11RenderTargetView *mvRtv = nullptr;
static ID3D11Texture2D *depthTex = nullptr; static ID3D11ShaderResourceView *depthSrv = nullptr;
static ID3D11Texture2D *kindTex = nullptr; static ID3D11ShaderResourceView *kindSrv = nullptr;
static UINT mvW = 0, mvH = 0; static bool failed = false; static double fedT = -1e9;
static bool Here() { return fits && g_shared.gameCam; }   // this game's vectors can be made
static bool Feeding() { return fits && Now() - fedT < 0.5; }
static Cam last; static bool lastOk = false; static int frames = 0, fed = 0, noCam = 0, noDepth = 0; static double logT = 0.0;
static void Release()
{
    SafeRelease(ps); SafeRelease(cb); SafeRelease(mvRtv); SafeRelease(mvTex); SafeRelease(depthSrv); SafeRelease(depthTex); SafeRelease(kindSrv); SafeRelease(kindTex); fedT = -1e9;
    mvW = mvH = 0; failed = lastOk = false;
    for (Depth &d : depths) { d.res = 0; d.n = 0; }
    for (Depth &d : kinds) { d.res = 0; d.n = 0; }
    std::lock_guard<std::mutex> l(lk); cams.clear(); bound = 0; have = false;
}
static void Fail(const char *w) { failed = true; LOGW("BFI Presenter: the game's camera (test): %s -- the picture's own motion is used", w); }
// On the game's immediate context, before its frame's motion is taken (gmo::AtPresent11)
static void AtPresent()
{
    if (!fits || !g_dev11 || !g_ctx11 || !g_stage[0]) return;
    const D3D12_RESOURCE_DESC sd = g_stage[0]->GetDesc();
    scrW = (UINT)sd.Width; scrH = sd.Height;
    if (!Working() || failed) { lastOk = false; return; }
    frames++;
    Cam c; bool ok; int w, u;
    { std::lock_guard<std::mutex> l(lk); c = cur; ok = have; have = false; w = writes; u = uses; }
    auto most = [](Depth *t, uint32_t &bn) { int best = -1; bn = 0; for (int i = 0; i < 8; i++) { const uint32_t n = t[i].n.exchange(0); if (t[i].res.load() && n > bn) { bn = n; best = i; } } return best >= 0 ? t[best].res.load() : (uint64_t)0; };
    uint32_t bn = 0, kn = 0;
    const uint64_t dr = most(depths, bn), kr = most(kinds, kn);
    if (Now() - logT > 10.0)
    {
        static int logs = 0;
        if (logT > 0.0 && logs++ < 200)
            LOGI("BFI Presenter: the game's camera (test): last 10 s: %d frames, vectors made for %d, no camera in %d, no depth in %d | a frame: %.1f cameras written, used %.1f times, depth drawn to %u times, with the picture that marks people %u | at %.1f %.1f %.1f, looking %.2f %.2f %.2f, its own step aside %.3f %.3f px",
                 frames, fed, noCam, noDepth, (double)w / std::max(1, frames), (double)u / std::max(1, frames), bn, kn, c.eye[0], c.eye[1], c.eye[2], c.dir[0], c.dir[1], c.dir[2], c.jx * 0.5f * scrW, c.jy * 0.5f * scrH);
        logT = Now(); frames = fed = noCam = noDepth = 0;
        std::lock_guard<std::mutex> l(lk); writes = uses = 0;
    }
    if (!ok) { noCam++; lastOk = false; return; }         // a menu, a load: the game drew no scene
    if (!dr) { noDepth++; lastOk = false; return; }
    const Cam was = last; const bool wasOk = lastOk;
    last = c; lastOk = true;
    if (!wasOk) return;
    double m[4][4];
    if (!Reproject(c, was, m)) return;
    auto *dt = (ID3D11Texture2D *)dr;
    D3D11_TEXTURE2D_DESC dd = {};
    dt->GetDesc(&dd);
    if (depthTex != dt)
    {
        SafeRelease(depthSrv); SafeRelease(depthTex);
        D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
        sv.Format = gmo::DepthView(dd.Format); sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; sv.Texture2D.MipLevels = 1;
        if (sv.Format == DXGI_FORMAT_UNKNOWN || FAILED(g_dev11->CreateShaderResourceView(dt, &sv, &depthSrv))) { depthSrv = nullptr; Fail("its depth can't be read"); return; }
        depthTex = dt; dt->AddRef();
        LOGI("BFI Presenter: the game's camera (test): depth %ux%u format %d", dd.Width, dd.Height, (int)dd.Format);
    }
    if ((uint64_t)kindTex != kr)
    {
        SafeRelease(kindSrv); SafeRelease(kindTex);
        if (kr)
        {
            auto *kt = (ID3D11Texture2D *)kr;
            D3D11_TEXTURE2D_DESC kd = {};
            kt->GetDesc(&kd);
            D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
            sv.Format = DXGI_FORMAT_R10G10B10A2_UNORM; sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; sv.Texture2D.MipLevels = 1;
            const HRESULT hr = g_dev11->CreateShaderResourceView(kt, &sv, &kindSrv);
            if (FAILED(hr)) kindSrv = nullptr;
            kindTex = kt; kt->AddRef();
            static int n = 0;
            if (n++ < 10) LOGI("BFI Presenter: the game's camera (test): people are marked in a %ux%u picture of format %d: %s", kd.Width, kd.Height, (int)kd.Format, kindSrv ? "their motion is measured from the picture" : "it can't be read");
        }
    }
    if (!ps)
    {
        ID3DBlob *b = nullptr, *e = nullptr;
        const HMODULE dc = LoadLibraryA("d3dcompiler_47.dll");
        const PFN_D3DCompile comp = dc ? (PFN_D3DCompile)(void *)GetProcAddress(dc, "D3DCompile") : nullptr;
        if (comp) comp(kCamShader, sizeof(kCamShader) - 1, "BFIGameCam", nullptr, nullptr, "PSGameCam", "ps_5_0", 1 << 15, 0, &b, &e);
        SafeRelease(e);
        D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = 80; bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (!b || FAILED(g_dev11->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &ps)) || FAILED(g_dev11->CreateBuffer(&bd, nullptr, &cb))) { SafeRelease(b); Fail("its pass could not be made"); return; }
        SafeRelease(b);
    }
    const UINT W = (dd.Width + 1) / 2, H = (dd.Height + 1) / 2;
    if (!mvTex || mvW != W || mvH != H)
    {
        SafeRelease(mvRtv); SafeRelease(mvTex);
        D3D11_TEXTURE2D_DESC td = {}; td.Width = W; td.Height = H; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R32G32_FLOAT /* the mark leaves too little of 16 bits */; td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(g_dev11->CreateTexture2D(&td, nullptr, &mvTex)) || FAILED(g_dev11->CreateRenderTargetView(mvTex, nullptr, &mvRtv))) { Fail("no memory for its vectors"); return; }
        mvW = W; mvH = H;
    }
    if (!gmo::EnsureGpu11()) return;
    ID3D11DeviceContext1 *c1 = nullptr;
    if (FAILED(g_ctx11->QueryInterface(IID_PPV_ARGS(&c1))) || !c1) return;
    float k[20];
    for (int i = 0; i < 16; i++) k[i] = (float)m[i / 4][i % 4];
    k[16] = (float)dd.Width; k[17] = (float)dd.Height; k[18] = kindSrv ? 1.0f : 0.0f; k[19] = kNone;
    ID3DDeviceContextState *prev = nullptr;
    c1->SwapDeviceContextState(gmo::st11, &prev);
    c1->UpdateSubresource(cb, 0, nullptr, k, 0, 0);
    c1->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); c1->IASetInputLayout(nullptr);
    c1->VSSetShader(gmo::vs11, nullptr, 0); c1->PSSetShader(ps, nullptr, 0); c1->PSSetConstantBuffers(3, 1, &cb);
    { ID3D11ShaderResourceView *sv[2] = { depthSrv, kindSrv }; c1->PSSetShaderResources(6, 2, sv); } c1->RSSetState(gmo::rs11);
    const D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)W, (float)H, 0.0f, 1.0f }; c1->RSSetViewports(1, &vp);
    c1->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF); c1->OMSetDepthStencilState(nullptr, 0); c1->OMSetRenderTargets(1, &mvRtv, nullptr);
    c1->Draw(3, 0);
    ID3D11ShaderResourceView *none[2] = {}; ID3D11RenderTargetView *noRt = nullptr;
    c1->PSSetShaderResources(6, 2, none); c1->OMSetRenderTargets(1, &noRt, nullptr);
    c1->SwapDeviceContextState(prev, nullptr);
    if (prev) prev->Release();
    c1->Release();
    // handed on as a DLSS call's would be
    slp::Res res[2] = {}; slp::Tag tag[2] = {};
    tag[0].res = &res[0]; tag[0].bufType = 0; tag[1].res = &res[1]; tag[1].bufType = 1;
    slp::Consts sc = {};
    sc.mvecScale[0] = sc.mvecScale[1] = 1.0f; sc.cameraMotionIncluded = 1; sc.mvInvalid = kNone;
    const double zn = -c.proj[2][2] + c.proj[2][3], zf = -c.proj[2][2] * 1000.0 + c.proj[2][3];   // the depth of something 1 and 1000 away
    sc.depthInverted = zn > zf / 1000.0 ? 1 : 0;
    const double mx = c.eye[0] - was.eye[0], my = c.eye[1] - was.eye[1], mz = c.eye[2] - was.eye[2], dot = c.dir[0] * was.dir[0] + c.dir[1] * was.dir[1] + c.dir[2] * was.dir[2];
    const double len = sqrt((c.dir[0] * c.dir[0] + c.dir[1] * c.dir[1] + c.dir[2] * c.dir[2]) * (was.dir[0] * was.dir[0] + was.dir[1] * was.dir[1] + was.dir[2] * was.dir[2]));
    sc.reset = mx * mx + my * my + mz * mz > 16.0 || (len > 0.0 && dot < 0.87 * len) ? 1 : 0;   // a cut: further than anyone moves or turns in a frame
    const slp::Tag *tg[2] = { &tag[0], &tag[1] };
    { std::lock_guard<std::mutex> l(gmo::lk); gmo::Feed11(g_ctx11, mvTex, dt, tg, sc, true); }
    fed++; fedT = Now();
    static bool said = false;
    if (!said) { said = true; LOGI("BFI Presenter: the game's camera (test): vectors made from its depth (%s) and camera", sc.depthInverted ? "reversed" : "standard"); }
}
}
#else
namespace gcam { static inline void Register(bool) {} static inline void Release() {} static inline void AtPresent() {} static bool Here() { return false; }
static bool Feeding() { return false; } }
#endif
