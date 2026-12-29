// dx/bfi_stillhud11.h -- included in bfi_presenter.cpp (namespace gmo): dx/bfi_stillhud.h on the game's D3D11 context (1.0.80 t54)
namespace stillhud11
{
static ID3D11Texture2D *count[2] = {}, *kept = nullptr; static ID3D11RenderTargetView *rtv[2] = {}; static ID3D11ShaderResourceView *srv[2] = {}, *keptSrv = nullptr;
static ID3D11PixelShader *ps[2] = {};
static void Drop()
{
    for (int i = 0; i < 2; i++) { SafeRelease(rtv[i]); SafeRelease(srv[i]); SafeRelease(count[i]); }
    SafeRelease(keptSrv); SafeRelease(kept); stillhud::keepSeq = 0;
}
static void Release() { Drop(); SafeRelease(ps[0]); SafeRelease(ps[1]); stillhud::failed = false; }
static bool Ready(ID3D11Texture2D *frame)
{
    using namespace stillhud;
    if (failed) return false;
    for (int i = 0; i < 2; i++)
        if (!ps[i] && (!g_shBlob[kShStill + i] || FAILED(g_dev11->CreatePixelShader(g_shBlob[kShStill + i]->GetBufferPointer(), g_shBlob[kShStill + i]->GetBufferSize(), nullptr, &ps[i]))))
        { ps[i] = nullptr; Fail("its shaders could not be created (DX11)"); return false; }
    D3D11_TEXTURE2D_DESC d = {}; frame->GetDesc(&d);
    if (kept && fW == d.Width && fH == d.Height && cF == d.Format && cW == flowW && cH == flowH) return true;
    Drop();
    fW = d.Width; fH = d.Height; cF = d.Format; cW = flowW; cH = flowH; cur = 0;
    D3D11_TEXTURE2D_DESC n = {}; n.Width = fW; n.Height = fH; n.MipLevels = n.ArraySize = 1; n.Format = cF; n.SampleDesc.Count = 1; n.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bool ok = SUCCEEDED(g_dev11->CreateTexture2D(&n, nullptr, &kept)) && (keptSrv = lens11::View(kept)) != nullptr;
    n.Width = cW; n.Height = cH; n.Format = DXGI_FORMAT_R8_UNORM; n.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    for (int i = 0; i < 2 && ok; i++)
        ok = SUCCEEDED(g_dev11->CreateTexture2D(&n, nullptr, &count[i])) && SUCCEEDED(g_dev11->CreateRenderTargetView(count[i], nullptr, &rtv[i])) && SUCCEEDED(g_dev11->CreateShaderResourceView(count[i], nullptr, &srv[i]));
    if (!ok) { Drop(); Fail("no memory for its textures (DX11)"); }
    return ok;
}
// The motion of slot s was just drawn, the state of our own (st11) is set and the viewport is the motion's
static void Look(ID3D11DeviceContext1 *c, ID3D11Texture2D *frame, ID3D11Texture2D *flowT, ID3D11RenderTargetView *flowR, ID3D11ShaderResourceView *lens, unsigned seqNow, bool linear)
{
    using namespace stillhud;
    if (!frame || !flowT || !flowR || !Ready(frame)) return;
    const bool have = keepSeq != 0 && keepSeq + 1 == seqNow;
    static bool fresh = true;
    if (!have && (keepSeq == 0 || seqNow - keepSeq > 60)) fresh = true;
    if (have)
    {
        ID3D11ShaderResourceView *fs = lens11::View(frame), *ms = lens11::View(flowT);
        if (fs && ms)
        {
            const GConsts g = Set(cW, cH, linear, fresh, lens != nullptr);
            const int to = 1 - cur;
            c->UpdateSubresource(cb11, 0, nullptr, &g, 0, 0);
            ID3D11ShaderResourceView *v[6] = { lens, fs, keptSrv, srv[cur], nullptr, ms }, *none[6] = {};
            c->OMSetRenderTargets(1, &rtv[to], nullptr); c->PSSetShaderResources(7, 6, v); c->PSSetShader(ps[0], nullptr, 0); c->Draw(3, 0);
            c->PSSetShaderResources(7, 6, none);
            c->OMSetRenderTargets(1, &flowR, nullptr); c->PSSetShaderResources(10, 1, &srv[to]); c->PSSetShader(ps[1], nullptr, 0); c->Draw(3, 0);
            c->PSSetShaderResources(7, 6, none);
            cur = to; fresh = false;
        }
        SafeRelease(fs); SafeRelease(ms);
    }
    c->CopyResource(kept, frame);
    keepSeq = seqNow;
}
}
