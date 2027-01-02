// dx/bfi_lens11.h -- included in bfi_presenter.cpp (namespace gmo): the lens of common/bfi_lens.h on DX11 (1.0.80 t46).
//
// Two maps: 0 from the HUD capture's copies to the finished picture (the HUD layer's mask), 1 from the frame before ReShade's effects
// (what stands still is looked for there). Drawn and read under the submit lock.
namespace lens11
{
static lens::Watch w;
static ID3D11Texture2D *tex[2] = {}; static ID3D11ShaderResourceView *srv[2] = {};
static ID3D11PixelShader *psLook = nullptr, *psBend = nullptr;
static ID3D11Texture2D *half = nullptr, *back = nullptr;
static ID3D11RenderTargetView *halfRtv = nullptr;
static ID3D11Texture2D *pre = nullptr;                   // this frame from before ReShade's effects (none: null), pfx's own
static int step = 0, waitN = 0;                          // 0 idle, 1 being copied, 2 compared by the thread
static bool withPre = false, failed = false;

static ID3D11ShaderResourceView *Srv(int i) { return g_shared.hudLens && w.one[i].r == 2 ? srv[i] : nullptr; }
static ID3D11ShaderResourceView *Any() { return Srv(0) ? Srv(0) : Srv(1); }        // for the game's vectors
static ID3D11ShaderResourceView *View(ID3D11Texture2D *t)
{
    D3D11_TEXTURE2D_DESC d = {}; t->GetDesc(&d);
    D3D11_SHADER_RESOURCE_VIEW_DESC sv = {}; sv.Format = ColorView(d.Format) != DXGI_FORMAT_UNKNOWN ? ColorView(d.Format) : d.Format;
    sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; sv.Texture2D.MipLevels = 1;
    ID3D11ShaderResourceView *v = nullptr;
    return SUCCEEDED(g_dev11->CreateShaderResourceView(t, &sv, &v)) ? v : nullptr;
}
static void DropMaps() { w.Reset(); for (int i = 0; i < 2; i++) { SafeRelease(srv[i]); SafeRelease(tex[i]); } }
static void Release()
{
    DropMaps(); step = 0; failed = false; pre = nullptr;
    SafeRelease(psLook); SafeRelease(psBend); SafeRelease(halfRtv); SafeRelease(half); SafeRelease(back);
}
static void Draw(ID3D11DeviceContext1 *c, ID3D11PixelShader *ps, ID3D11RenderTargetView *rt, UINT W, UINT H,
                 ID3D11ShaderResourceView *t7, ID3D11ShaderResourceView *t8, ID3D11ShaderResourceView *t9, ID3D11ShaderResourceView *t12, UINT flags)
{
    GConsts lc = {}; lc.flags = flags;
    c->UpdateSubresource(cb11, 0, nullptr, &lc, 0, 0);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); c->IASetInputLayout(nullptr);
    c->VSSetShader(vs11, nullptr, 0); c->PSSetShader(ps, nullptr, 0); c->PSSetConstantBuffers(1, 1, &cb11); c->RSSetState(rs11);
    c->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF); c->OMSetDepthStencilState(nullptr, 0);
    ID3D11ShaderResourceView *v[6] = { t7, t8, t9, nullptr, nullptr, t12 }, *n[6] = {};
    const D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)W, (float)H, 0.0f, 1.0f };
    c->OMSetRenderTargets(1, &rt, nullptr); c->PSSetShaderResources(7, 6, v); c->RSSetViewports(1, &vp);
    c->Draw(3, 0);
    c->PSSetShaderResources(7, 6, n); c->OMSetRenderTargets(0, nullptr, nullptr);
}
static void Upload(int i)
{
    float m[lens::PH * lens::PW]; w.Pack(i, m);
    if (!tex[i])
    {
        D3D11_TEXTURE2D_DESC d = {}; d.Width = lens::PW; d.Height = lens::PH; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_R32_FLOAT; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(g_dev11->CreateTexture2D(&d, nullptr, &tex[i])) || !(srv[i] = View(tex[i]))) { SafeRelease(tex[i]); return; }
    }
    g_ctx11->UpdateSubresource(tex[i], 0, nullptr, m, lens::PW * 4, 0);
}
// The HUD layer's pass just ran (the state is set aside, cap11Lk held): fin the finished picture, hud the game's frame with its HUD
static void Tick(ID3D11DeviceContext1 *c, ID3D11ShaderResourceView *fin, ID3D11ShaderResourceView *hud, bool lin)
{
    if (failed || !g_shared.hudLens) return;
    if (step == 2)
    {
        if (!w.done.load()) return;
        const int fresh = w.Finish(Now());
        c->Unmap(back, 0); step = 0;
        for (int i = 0; i < 2; i++) if (fresh & (1 << i)) Upload(i);
        return;
    }
    if (step == 1)
    {
        if (++waitN < 4) return;
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (FAILED(c->Map(back, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) { if (waitN > 600) step = 0; return; }
        if (!w.Start(m.pData, m.RowPitch, 4, withPre ? 2 : 1)) { c->Unmap(back, 0); step = 0; failed = true; return; }
        step = 2;
        return;
    }
    if (Now() < w.nextT) return;
    const UINT W = g_srcW ? g_srcW : g_desc.Width, H = g_srcH ? g_srcH : g_desc.Height;
    if (W != cap11Desc.Width || H != cap11Desc.Height || W < 900 || H < 500) { w.nextT = Now() + 5.0; return; }
    if (w.W != (int)W / 2 || w.H != (int)H / 2)
    {
        SafeRelease(halfRtv); SafeRelease(half); SafeRelease(back); DropMaps(); w.W = (int)W / 2; w.H = (int)H / 2;
        D3D11_TEXTURE2D_DESC d = {}; d.Width = W / 2; d.Height = H / 2; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_R16G16B16A16_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_RENDER_TARGET;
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
    Draw(c, psLook, halfRtv, W / 2, H / 2, nullptr, fin, hud, pv, lin ? 8u : 0u);
    SafeRelease(pv);
    c->CopyResource(back, half);
    step = 1; waitN = 0;
}
}
