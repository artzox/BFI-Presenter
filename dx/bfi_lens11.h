// dx/bfi_lens11.h -- included in bfi_presenter.cpp (namespace gmo): the lens of dx/bfi_lens.h on DX11 (1.0.80 t46).
//
// Now and then the finished picture, the HUD capture's frame and the one from before ReShade's effects are drawn small into one texture,
// read back when the graphics card is done with it, and compared on a thread of its own at low priority. The game never waits for it.
// Two maps: 0 from the HUD capture's copies to the finished picture (the HUD layer's mask), 1 from the frame before ReShade's effects
// (what stands still is looked for there). Drawn and read under the submit lock.
namespace lens11
{
struct One { lens::Sum sum; lens::Map map, now; int r = 0; ID3D11Texture2D *t = nullptr; ID3D11ShaderResourceView *v = nullptr; bool said = false; };
static One one[2];
static ID3D11PixelShader *psLook = nullptr, *psBend = nullptr;
static ID3D11Texture2D *half = nullptr, *back = nullptr;
static ID3D11RenderTargetView *halfRtv = nullptr;
static ID3D11Texture2D *pre = nullptr;                   // this frame from before ReShade's effects (none: null), pfx's own
static UINT hw = 0, hh = 0;
static int step = 0, looks = 0, waitN = 0;               // 0 idle, 1 being copied, 2 compared by the thread
static bool withPre = false, failed = false;
static double nextT = 0.0;
static HANDLE thread = nullptr;
static volatile bool stop = false;
static std::atomic<bool> done{false};
static D3D11_MAPPED_SUBRESOURCE mapped = {};

static ID3D11ShaderResourceView *Srv(int i) { return g_shared.hudLens && one[i].r == 2 ? one[i].v : nullptr; }
static ID3D11ShaderResourceView *View(ID3D11Texture2D *t)
{
    D3D11_TEXTURE2D_DESC d = {}; t->GetDesc(&d);
    D3D11_SHADER_RESOURCE_VIEW_DESC sv = {}; sv.Format = ColorView(d.Format) != DXGI_FORMAT_UNKNOWN ? ColorView(d.Format) : d.Format;
    sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; sv.Texture2D.MipLevels = 1;
    ID3D11ShaderResourceView *v = nullptr;
    return SUCCEEDED(g_dev11->CreateShaderResourceView(t, &sv, &v)) ? v : nullptr;
}
static void Release()
{
    stop = true;
    if (thread) { WaitForSingleObject(thread, INFINITE); CloseHandle(thread); thread = nullptr; }
    stop = false; done = false; step = 0; looks = 0; nextT = 0.0; failed = false; pre = nullptr; mapped = {};
    for (One &o : one) { SafeRelease(o.v); SafeRelease(o.t); o = One(); }
    SafeRelease(psLook); SafeRelease(psBend); SafeRelease(halfRtv); SafeRelease(half); SafeRelease(back); hw = hh = 0;
}
static void Draw(ID3D11DeviceContext1 *c, ID3D11PixelShader *ps, ID3D11RenderTargetView *rt, UINT w, UINT h,
                 ID3D11ShaderResourceView *t8, ID3D11ShaderResourceView *t9, ID3D11ShaderResourceView *t11, ID3D11ShaderResourceView *t12, UINT flags)
{
    GConsts lc = {}; lc.flags = flags;
    c->UpdateSubresource(cb11, 0, nullptr, &lc, 0, 0);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); c->IASetInputLayout(nullptr);
    c->VSSetShader(vs11, nullptr, 0); c->PSSetShader(ps, nullptr, 0); c->PSSetConstantBuffers(1, 1, &cb11); c->RSSetState(rs11);
    c->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF); c->OMSetDepthStencilState(nullptr, 0);
    ID3D11ShaderResourceView *v[5] = { t8, t9, nullptr, t11, t12 }, *n[5] = {};
    const D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)w, (float)h, 0.0f, 1.0f };
    c->OMSetRenderTargets(1, &rt, nullptr); c->PSSetShaderResources(8, 5, v); c->RSSetViewports(1, &vp);
    c->Draw(3, 0);
    c->PSSetShaderResources(8, 5, n); c->OMSetRenderTargets(0, nullptr, nullptr);
}
static DWORD WINAPI Compare(LPVOID)
{
    lens::Plane a, b;
    auto take = [&](lens::Plane &p, int ch)
    {
        p.w = (int)hw; p.h = (int)hh; p.v.resize((size_t)hw * hh);
        for (UINT y = 0; y < hh && !stop; y++)
        {
            const uint16_t *s = (const uint16_t *)((const uint8_t *)mapped.pData + (size_t)y * mapped.RowPitch) + ch;
            float *o = &p.v[(size_t)y * hw];
            for (UINT x = 0; x < hw; x++) o[x] = s[x * 4] * (1.0f / 65535.0f);
        }
        if (!stop) lens::Prepare(p);
    };
    take(a, 0);
    for (int i = 0; i < 2 && !stop; i++) if (i == 0 || withPre) { take(b, 1 + i); if (!stop) lens::Look(a, b, one[i].sum, &stop); }
    done = true;
    return 0;
}
static void Decide(int i)
{
    One &o = one[i];
    if (o.sum.gone >= 2) { o.sum = lens::Sum(); looks = 0; return; }   // bent another way now: measured anew, the old map until then
    const int r = lens::Make(o.sum, o.map);
    if (r == 0) return;
    float reach = 0.0f;
    for (int y = 0; y < lens::NY; y++) for (int x = 0; x < lens::NX; x++) for (int c = 0; c < 2; c++) reach = std::max(reach, std::fabs(o.map.d[y][x][c] - o.now.d[y][x][c]));
    if (r == 2 && (o.r != 2 || reach > 0.6f))
    {
        if (!o.t)
        {
            D3D11_TEXTURE2D_DESC d = {}; d.Width = lens::NX; d.Height = lens::NY; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_R32G32_FLOAT; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(g_dev11->CreateTexture2D(&d, nullptr, &o.t)) || !(o.v = View(o.t))) { SafeRelease(o.t); return; }
        }
        g_ctx11->UpdateSubresource(o.t, 0, nullptr, o.map.d, (UINT)sizeof(o.map.d[0]), 0);
        o.now = o.map;
    }
    if (r != o.r || !o.said)
    {
        o.said = true;
        if (r == 2) LOGI("BFI Presenter: %s is bent in the finished picture, by up to %.0f pixels (a lens or curved screen, e.g. in a ReShade effect) -- followed (FrameWarpHudLens)",
                         i ? "the frame from before ReShade's effects" : "the game's HUD", o.map.most);
        else LOGI("BFI Presenter: %s lies in the finished picture where it was drawn (no lens)", i ? "the frame from before ReShade's effects" : "the game's HUD");
    }
    o.r = r;
}
// The HUD layer's pass just ran (the state is set aside, cap11Lk held): fin the finished picture, hud the game's frame with its HUD
static void Tick(ID3D11DeviceContext1 *c, ID3D11ShaderResourceView *fin, ID3D11ShaderResourceView *hud, bool lin)
{
    if (failed || !g_shared.hudLens) return;
    if (step == 2)
    {
        if (!done.load()) return;
        WaitForSingleObject(thread, INFINITE); CloseHandle(thread); thread = nullptr; done = false;
        c->Unmap(back, 0); mapped = {}; step = 0;
        looks++;
        Decide(0); if (withPre) Decide(1);
        const bool known = one[0].r != 0 && (one[1].r != 0 || !withPre);
        nextT = Now() + (looks < 8 ? 0.5 : known ? 10.0 : looks < 60 ? 1.0 : 5.0);
        return;
    }
    if (step == 1)
    {
        if (++waitN < 4) return;
        if (FAILED(c->Map(back, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped))) { mapped = {}; if (waitN > 600) step = 0; return; }
        done = false; stop = false;
        thread = CreateThread(nullptr, 0, Compare, nullptr, CREATE_SUSPENDED, nullptr);
        if (!thread) { c->Unmap(back, 0); mapped = {}; step = 0; failed = true; return; }
        SetThreadPriority(thread, THREAD_PRIORITY_LOWEST); ResumeThread(thread);
        step = 2;
        return;
    }
    if (Now() < nextT) return;
    const UINT w = g_srcW ? g_srcW : g_desc.Width, h = g_srcH ? g_srcH : g_desc.Height;
    if (w != cap11Desc.Width || h != cap11Desc.Height || w < 1280 || h < 720) { nextT = Now() + 5.0; return; }
    if (hw != w / 2 || hh != h / 2)
    {
        SafeRelease(halfRtv); SafeRelease(half); SafeRelease(back); hw = w / 2; hh = h / 2;
        for (One &o : one) { SafeRelease(o.v); SafeRelease(o.t); o = One(); }
        D3D11_TEXTURE2D_DESC d = {}; d.Width = hw; d.Height = hh; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_R16G16B16A16_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_RENDER_TARGET;
        bool ok = SUCCEEDED(g_dev11->CreateTexture2D(&d, nullptr, &half)) && SUCCEEDED(g_dev11->CreateRenderTargetView(half, nullptr, &halfRtv));
        d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ok = ok && SUCCEEDED(g_dev11->CreateTexture2D(&d, nullptr, &back));
        if (!ok) { failed = true; return; }
    }
    if (!psLook || !psBend)
    {
        ID3DBlob *a = g_shBlob[kShLensLook], *b = g_shBlob[kShLensBend];
        if (!a || !b || FAILED(g_dev11->CreatePixelShader(a->GetBufferPointer(), a->GetBufferSize(), nullptr, &psLook)) ||
            FAILED(g_dev11->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &psBend))) { failed = true; return; }
    }
    ID3D11ShaderResourceView *pv = pre ? View(pre) : nullptr;
    withPre = pv != nullptr;
    Draw(c, psLook, halfRtv, hw, hh, fin, hud, nullptr, pv, lin ? 8u : 0u);
    SafeRelease(pv);
    c->CopyResource(back, half);
    step = 1; waitN = 0;
}
}
