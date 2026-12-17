// ============================================================================
// BFI Presenter -- HUD capture (1.0.60 test, HudCapture=1, ini only, DX12 64-bit)
//
// Copyright (C) 2026 artzox -- https://github.com/artzox/BFI-Presenter
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The frame without its HUD, taken by the presenter itself where the game hands none over (DLSS frame generation off).
// The HUD capture probe (God of War Ragnarok) showed the pattern: the finished scene is drawn into a texture the frame's
// size with one full-screen pass, the HUD is drawn into the same texture after it (indexed quads), and one more
// full-screen pass puts it into the back buffer. So: the render target bound on each command list is followed (per
// recording thread -- a list is recorded on one thread at a time); a full-screen pass (3 vertices, one instance) into a
// frame-sized target marks it; the next draw into that target that is not a full-screen pass is taken as the HUD's
// first, and right before it the target is copied on the game's list (gmo::CaptureHudLess). The last copy before the
// Present is the frame's HUD-less picture. Not while the game tags a HUD-less picture itself.
// ============================================================================
#pragma once
#include <unordered_map>

namespace hc
{
using namespace reshade::api;

static bool enabled = false;
static std::mutex lk;
struct TL { command_list *cl = nullptr; ID3D12Resource *rt = nullptr; bool full = false; command_list *vpCl = nullptr; float vpW = 0.0f, vpH = 0.0f; };
static thread_local TL tl;
static std::atomic<ID3D12Resource *> lastFull{nullptr};         // the frame-sized target the last full-screen pass went into
static std::atomic<uint32_t> lastFullAt{0};                       // the Present count when it was marked (t5)
// 1.0.72 t10: targets marked by an indexed full-screen pass, several at once (Hellraiser: its tone mapping marked the target
// its HUD goes into, then other indexed full-screen passes into other frame-sized targets took the one mark before the
// HUD's first draw -- copies on only 6-56 of 400 frames, and frames without one used an older frame's: the HUD mask then
// covered 90-96% of a moving picture)
static const int kIdxMarks = 4;
static ID3D12Resource *idxMark[kIdxMarks] = {}; static uint32_t idxMarkAt[kIdxMarks] = {};   // under lk
static std::atomic<uint32_t> presents{0};
static std::atomic<ID3D12Resource *> capRes{nullptr};           // copied before its HUD this frame: copied again after it (t7)
static std::atomic<uint32_t> secFinals{0};
static std::atomic<command_list *> capList{nullptr};             // 1.0.66 t6: the list the copy before the HUD was made in
static std::atomic<uint32_t> secAfterUi{0};
static std::atomic<ID3D12Resource *> finals[4] = { {nullptr}, {nullptr}, {nullptr}, {nullptr} };   // t9: copied to the back buffer lately
static std::atomic<int> finalsI{0};
static std::atomic<uint32_t> secAfFinalSeen{0};
static std::atomic<uint32_t> secAfMarks{0}, secAfNoMark{0}, secAfOld{0}, secAfMany{0}, secAfFail{0};   // t8: why not (the log)                       // t6: copies before the last draws, with the HUD texture too
static std::atomic<uint32_t> capDraws{0};                         // t28: draws into it between the two copies (the log)
static std::atomic<int> capLogLeft{8};
static std::atomic<uint32_t> capAt{0};                            // t29: the Present count at the copy before the HUD
static std::atomic<int> capFinalsN{0};                            // and copies after it since
// t11: Unreal Engine's HUD texture -- a frame-sized target cleared, drawn into (not a full-screen pass), then switched from
// render target: copied right before that switch
// t18: up to two a frame (Directive 8020 draws its HUD into one and one more element into a second; both are blended)
static std::atomic<ID3D12Resource *> uiCand[2] = { {nullptr}, {nullptr} };
static std::atomic<bool> uiDrawn[2] = { {false}, {false} };
static std::atomic<int> uiCandN{0};                            // candidates this frame
// 1.0.65: a HUD texture copied this frame and bound again (Control Resonant draws its prompts and button hints into the same
// texture in later passes, after the first switch): copied again at its next switch -- the last copy is the one used
static std::atomic<ID3D12Resource *> uiCopied[2] = { {nullptr}, {nullptr} };
static std::atomic<uint32_t> uiCopiedAt[2] = { {0}, {0} };
static std::atomic<int> uiRecopies{0};                         // this frame
static std::atomic<bool> uiAgain[2] = { {false}, {false} };    // the candidate is a texture bound again (nothing drawn: not "empty")
static std::atomic<uint32_t> secUiRecopies{0};
static std::atomic<int> recopyLogLeft{4};
// t20: a HUD texture was cleared, and the game's next copy of a frame-sized target not 8-bit is its scene, copied right
// before the HUD textures are blended over it (Directive 8020: the scene -> a copy, then one pass back into the scene)
static std::atomic<bool> uiSceneNext{false};
static std::atomic<uint32_t> secUiScene{0};
static std::atomic<int> sceneLogLeft{6};
static std::atomic<uint32_t> secUi{0}, secUiEmpty{0};
// hud2: the HUD texture copied at its switch, copied again at the game's copy to the back buffer (Returnal: its copy at the
// switch was empty, the HUD drawn into it after) -- the state its last barrier left it in, and a short trace of a few frames
static std::atomic<ID3D12Resource *> uiLast[2] = { {nullptr}, {nullptr} };
static std::atomic<uint32_t> uiLastState[2] = { {0}, {0} };
static std::atomic<uint32_t> uiLastAt[2] = { {0}, {0} };
static std::atomic<int> lateLogLeft{20};
static std::atomic<int> traceLines{0};
static std::atomic<uint32_t> traceFrame{0};
static bool Tracing();
static std::atomic<bool> uiSparseHc{false};   // hud7: the game redraws its HUD texture only when it changes
// hud5: per 10 s, which textures were taken as the HUD texture and what became of them (diagnostic)
static std::atomic<uint32_t> dClr[3] = {}, dSw[4] = {}, dCu[2] = {}, dNoUiFrames{0};
static std::atomic<bool> dUiThisFrame{false};
struct DPtr { ID3D12Resource *r; uint32_t clears, draws; UINT64 w; UINT h; int f; };
static DPtr dPtr[6] = {}; static int dPtrN = 0;
static void DNote(ID3D12Resource *r, bool clear)
{
    std::lock_guard<std::mutex> l(lk);
    for (int i = 0; i < dPtrN; i++) if (dPtr[i].r == r) { if (clear) dPtr[i].clears++; return; }
    if (dPtrN < 6) { const D3D12_RESOURCE_DESC d = r->GetDesc(); dPtr[dPtrN++] = { r, clear ? 1u : 0u, 0u, d.Width, d.Height, (int)d.Format }; }
}
// hud3: every 8-bit RGBA/BGRA target at least 960 wide the game draws into in a frame (any size: Returnal's HUD may be drawn
// at its render size), its draws and the state its last barrier left it in -- read back at the copy to the back buffer
struct UiSeen { ID3D12Resource *r; uint32_t draws; uint32_t state; uint32_t at; };
static UiSeen uiSeen[8] = {};
static int uiSeenN = 0;
static double diagT = 0.0;
static bool Rgba8(DXGI_FORMAT f)
{
    return f == DXGI_FORMAT_B8G8R8A8_TYPELESS || f == DXGI_FORMAT_B8G8R8A8_UNORM || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
           f == DXGI_FORMAT_R8G8B8A8_TYPELESS || f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
}
static thread_local bool seenRt = false;
static void SeenBind(ID3D12Resource *r)
{
    seenRt = false;
    if (!r) return;
    std::lock_guard<std::mutex> l(lk);
    for (int i = 0; i < uiSeenN; i++) if (uiSeen[i].r == r) { uiSeen[i].state = 0x4; seenRt = true; return; }
    const D3D12_RESOURCE_DESC d = r->GetDesc();
    if (d.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || d.Width < 960 || !Rgba8(d.Format) || uiSeenN >= 8) return;
    uiSeen[uiSeenN++] = { r, 0, 0x4, presents.load() }; seenRt = true;
}
static void SeenDraw(command_list *cl)
{
    if (!seenRt || tl.cl != cl || !tl.rt) return;
    std::lock_guard<std::mutex> l(lk);
    for (int i = 0; i < uiSeenN; i++) if (uiSeen[i].r == tl.rt) { uiSeen[i].draws++; return; }
}
static std::atomic<uint32_t> uiDraws{0};                       // t17: draws into the candidate (the log)
static std::atomic<int> uiLogLeft{120};   // hud1: more (diagnostic)                         // t17: the first candidates and copies, logged
// t14: the "full-screen pass, then the HUD in the same target" rule (God of War Ragnarok) only once the game has drawn for
// 5 s without the HUD-texture pattern (Unreal Engine) -- in Directive 8020's menus it copied a target of Unreal's in the
// first seconds, and the GPU hung in that copy
static std::atomic<bool> uiPattern{false};
// 1.0.63 (HudCaptureFloat, off by default; Control Resonant): the HUD drawn into a frame-sized 16-bit float texture of its
// own that is never cleared with a clear call -- taken as a HUD texture candidate when bound, dropped (for the session)
// if a full-screen pass goes into it: the scene, not a HUD
static std::atomic<bool> uiFloat[2] = { {false}, {false} };
static ID3D12Resource *notHud[8] = {}; static int notHudN = 0;    // under lk
static std::atomic<int> floatLogLeft{12};
static bool FloatHudFmt(DXGI_FORMAT f) { return f == DXGI_FORMAT_R16G16B16A16_FLOAT || f == DXGI_FORMAT_R16G16B16A16_TYPELESS; }
static std::atomic<double> uiDrawnT{0.0};     // 1.0.61: when the HUD texture last had something drawn into it
// 1.0.64: frames whose HUD texture had something drawn into it, and frames since the first such one -- a game that draws its
// HUD there most of the time (Oblivion Remastered) has no HUD on screen when it stays empty, and is left on the texture: the
// copies before and after a HUD then took a pass that draws the sky's moon as its HUD (a disc held still over the moving sky)
static std::atomic<long> uiDrawnFrames{0}, uiSinceFirst{0};
static std::atomic<bool> uiSteadyLogged{false};
static std::atomic<uint32_t> drawnFrames{0};
static std::atomic<uint32_t> secCaps{0}, secFrames{0};
// t13: whether the lists holding this frame's copies had been executed by its Present (the copies on the GPU in this frame's
// order) -- a list recorded ahead and executed after the Present would leave the presenter reading another frame's copies
static std::atomic<command_list *> befList{nullptr}, finList{nullptr};
static std::atomic<bool> befExec{false}, finExec{false}, befNew{false}, finNew{false};
static std::atomic<uint32_t> secBefExec{0}, secBefLate{0}, secFinExec{0}, secFinLate{0}, secNoBef{0}, secNoFin{0};
static void on_execute(command_queue *, command_list *cl)
{
    if (cl && befList.load() == cl) befExec = true;
    if (cl && finList.load() == cl) finExec = true;
}
static std::atomic<uint32_t> frameCaps{0};
static double logT = 0.0; static int logs = 0;

static bool ColorFmt(DXGI_FORMAT f)
{
    switch (f)
    {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R11G11B10_FLOAT:
        return true;
    default: return false;
    }
}
static bool FrameSized(ID3D12Resource *r)
{
    if (!r) return false;
    const D3D12_RESOURCE_DESC d = r->GetDesc();
    // t10: one mip, one layer, a colour format -- CopyResource into the single-mip copy was invalid for a target with a mip
    // chain or layers (a GPU hang in the copy, God of War Ragnarok); copies are of subresource 0 now as well
    return d.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && d.Width == g_desc.Width && d.Height == g_desc.Height && d.SampleDesc.Count == 1 &&
           d.MipLevels == 1 && d.DepthOrArraySize == 1 && ColorFmt(d.Format);
}
static inline bool On() { return enabled && g_active.load(std::memory_order_relaxed) && !g_dx11.load(std::memory_order_relaxed); }

// ---- DX11 (1.0.60): the frame before and after its HUD only (God of War 2018: a full-screen pass into a frame-sized
// target, the HUD drawn into it, then a pass that reads it into the back buffer). DX11 has no barriers: the copy after
// the HUD is made when the game binds another target, if anything was drawn into it since (the last one stays).
static inline bool On11() { return enabled && g_active.load(std::memory_order_relaxed) && g_dx11.load(std::memory_order_relaxed); }
static std::atomic<uint64_t> bb11{0};                           // the game's back buffer (its Present)
static std::atomic<uint64_t> cap11{0}, lastFull11{0};
static std::atomic<uint32_t> cap11Draws{0}, lastFull11At{0};
struct TL11 { command_list *cl = nullptr; uint64_t rt = 0; bool full = false; };
static thread_local TL11 tl11;
static bool FrameSized11(uint64_t h)
{
    if (!h || h == bb11.load()) return false;
    ID3D11Texture2D *t = nullptr;
    if (FAILED(((IUnknown *)(uintptr_t)h)->QueryInterface(IID_PPV_ARGS(&t))) || !t) return false;
    D3D11_TEXTURE2D_DESC d = {};
    t->GetDesc(&d); t->Release();
    return d.Width == g_srcW && d.Height == g_srcH && d.MipLevels == 1 && d.ArraySize == 1 && d.SampleDesc.Count == 1 && ColorFmt(d.Format);
}
static void Bind11(command_list *cl, uint32_t count, const resource_view *rv)
{
    const uint64_t r = (count && rv && rv[0].handle) ? (uint64_t)(uintptr_t)hp::ViewRes(rv[0].handle) : 0;
    // the target the HUD went into left: copied again, if it was drawn into since
    const uint64_t c = cap11.load();
    if (c && tl11.cl == cl && tl11.rt == c && r != c && cap11Draws.exchange(0) > 0)
    {
        if (presents.load() - capAt.load() > 1 || capFinalsN.load() >= 4) cap11 = 0;
        else if (gmo::CaptureHudFinal11((ID3D11DeviceContext *)(uintptr_t)cl->get_native(), (ID3D11Resource *)(uintptr_t)c)) { secFinals++; capFinalsN++; }
    }
    tl11.cl = cl; tl11.rt = r; tl11.full = FrameSized11(r);
}
static void Draw11(command_list *cl, bool fullScreen)
{
    if (tl11.cl != cl || !tl11.rt) return;
    if (tl11.rt == bb11.load()) { if (fullScreen) lastFull11 = 0; return; }
    if (!tl11.full) return;
    if (cap11.load() == tl11.rt)
    {
        if (fullScreen) cap11 = 0;                              // the next frame's scene
        else { cap11Draws++; return; }
    }
    if (drawnFrames.load() < 300) return;
    if (fullScreen) { lastFull11 = tl11.rt; lastFull11At = presents.load(); return; }
    uint64_t expect = tl11.rt;
    if (!lastFull11.compare_exchange_strong(expect, 0)) return;
    if (presents.load() - lastFull11At.load() > 1 || frameCaps.load() >= 4) return;
    if (gmo::CaptureHudLess11((ID3D11DeviceContext *)(uintptr_t)cl->get_native(), (ID3D11Resource *)(uintptr_t)tl11.rt))
    { frameCaps++; secCaps++; cap11 = tl11.rt; cap11Draws = 1; capAt = presents.load(); capFinalsN = 0; }
}
static void SetBB11(uint64_t r) { bb11 = r; }

static void on_bind_rt(command_list *cl, uint32_t count, const resource_view *rv, resource_view)
{
    if (!GameCmdList(cl)) return;    // 1.0.62: another device's list (e.g. a video player's)
    if (On11()) { Bind11(cl, count, rv); return; }
    if (!On()) return;
    ID3D12Resource *r = (count && rv && rv[0].handle) ? hp::ViewRes(rv[0].handle) : nullptr;   // views followed by the probe's table
    tl.cl = cl; tl.rt = r; tl.full = FrameSized(r);
    if (g_running.load()) SeenBind(r); else seenRt = false;
    if (Tracing())
    {
        ID3D12Resource *r1 = (count > 1 && rv[1].handle) ? hp::ViewRes(rv[1].handle) : nullptr;
        const D3D12_RESOURCE_DESC d = r ? r->GetDesc() : D3D12_RESOURCE_DESC{};
        traceLines--;
        LOGI("BFI Presenter: HUD trace: frame %u list %p: bind %u targets: %p (%llux%u, format %d)%s, second %p%s", presents.load(), (void *)cl, count, (void *)r,
             (unsigned long long)d.Width, d.Height, (int)d.Format, (r && (r == uiCand[0].load() || r == uiLast[0].load())) ? " = HUD texture" : "",
             (void *)r1, (r1 && (r1 == uiCand[0].load() || r1 == uiLast[0].load())) ? " = HUD texture" : "");
    }
    if (tl.full && r && g_running.load())
        for (int k = 0; k < 2; k++)
            if (uiCopied[k].load() == r && uiCand[k].load() == nullptr && presents.load() - uiCopiedAt[k].load() <= 1 && uiRecopies.load() < 8)
            {
                uiRecopies++; secUiRecopies++;
                uiCand[k] = r; uiDrawn[k] = false; uiDraws = 0; uiAgain[k] = true;   // its kind (8-bit or float) stays as it was
                if (recopyLogLeft.load() > 0) { recopyLogLeft--; LOGI("BFI Presenter: HUD capture: frame %u: HUD texture %d (%p) bound again after its copy -- copied again when the game is done with it", presents.load(), k, (void *)r); }
                return;
            }
    if (g_shared.hudCaptureFloat && tl.full && FloatHudFmt(r->GetDesc().Format) && g_running.load())
    {
        for (UINT i = 0; i < g_bufCount; i++) if (g_virt[i] == r) return;
        for (int i = 0; i < 2; i++) if (uiCand[i].load() == r) return;     // already this frame's
        {
            std::lock_guard<std::mutex> l(lk);
            for (int i = 0; i < notHudN; i++) if (notHud[i] == r) return;
        }
        int k = uiCandN.load(); if (k > 1) return;
        uiCandN = k + 1;
        uiCand[k] = r; uiDrawn[k] = false; uiFloat[k] = true; uiDraws = 0; uiAgain[k] = false;
        if (floatLogLeft.load() > 0) { floatLogLeft--; LOGI("BFI Presenter: HUD capture: frame %u: 16-bit float HUD texture candidate %p bound (HudCaptureFloat)", presents.load(), (void *)r); }
    }
}
// a draw into the bound target: full-screen pass (marks it) or the first draw after one (copied before it)
static void Draw(command_list *cl, bool fullScreen, bool idxFull = false)
{
    if (Tracing() && tl.cl == cl && tl.rt && (tl.rt == uiCand[0].load() || tl.rt == uiLast[0].load()))
    { traceLines--; LOGI("BFI Presenter: HUD trace: frame %u list %p: draw into the HUD texture%s", presents.load(), (void *)cl, tl.rt == uiCand[0].load() ? "" : " (after its switch)"); }
    if (!On() || tl.cl != cl || !tl.full || !tl.rt) return;
    // t6: never the back buffer (the presenter's own stand-in: overlays such as Steam's draw into it at the Present, and a
    // copy there hung the GPU with t4-t5); the game's full-screen pass into it ends the frame's drawing, and the mark
    for (UINT i = 0; i < g_bufCount; i++)
        if (g_virt[i] == tl.rt) { if (fullScreen) lastFull = nullptr; return; }   // (indexed marks age out: one frame)
    for (int i = 0; i < 2; i++)
        if (uiCand[i].load() == tl.rt)
        {
            if (fullScreen && uiFloat[i].load())
            {
                // a full-screen pass: the scene or a post-processing target, not a HUD texture -- never taken again
                ID3D12Resource *expect = tl.rt;
                if (uiCand[i].compare_exchange_strong(expect, nullptr))
                {
                    std::lock_guard<std::mutex> l(lk);
                    if (notHudN < 8) notHud[notHudN++] = tl.rt;
                    if (floatLogLeft.load() > 0) { floatLogLeft--; LOGI("BFI Presenter: HUD capture: frame %u: float candidate %p got a full-screen pass -- not a HUD texture", presents.load(), (void *)tl.rt); }
                }
                uiFloat[i] = false;
                return;
            }
            uiDrawn[i] = true; uiDraws++;
            { std::lock_guard<std::mutex> l(lk); for (int j = 0; j < dPtrN; j++) if (dPtr[j].r == tl.rt) dPtr[j].draws++; }
            return;
        }
    // 1.0.66 t9, HudCaptureAfterHud: the game's last target, the one it copies to the back buffer (the Exodus demo: three in
    // turn) -- copied before the first draw a list makes into it, so what the frame's last list draws there is held too; t6-t8
    // waited for a full-screen pass to mark it, and this game draws those indexed (never taken as full-screen)
    if (g_shared.hudCaptureAfter && uiPattern.load() && !fullScreen && drawnFrames.load() >= 300 &&
        (capRes.load() != tl.rt || presents.load() - capAt.load() > 1))
    {
        bool fin = false;
        for (int i = 0; i < 4; i++) if (finals[i].load() == tl.rt) fin = true;
        if (fin)
        {
            secAfFinalSeen++;
            if (frameCaps.load() < 4)
            {
                ID3D12GraphicsCommandList *n = (ID3D12GraphicsCommandList *)(uintptr_t)cl->get_native();
                if (gmo::CaptureHudLess(n, tl.rt)) { frameCaps++; secCaps++; secAfterUi++; capRes = tl.rt; capList = cl; capDraws = 1; capAt = presents.load(); capFinalsN = 0; }
                else secAfFail++;
            }
            return;
        }
    }
    if (capRes.load() == tl.rt)
    {
        // t29: a full-screen pass into it again is the next frame's scene -- the HUD in it is finished
        if (fullScreen) capRes = nullptr;
        else
        {
            capDraws++;
            // 1.0.66 t6, HudCaptureAfterHud: with the game's HUD texture as well, the copy before is made again where a later
            // list draws into the target -- what is drawn there last (the Exodus demo: 4 icons straight onto the frame, after
            // its HUD texture is blended in) is all the copies differ by, not the HUD texture blended in before it
            if (g_shared.hudCaptureAfter && uiPattern.load() && capList.load() != cl && frameCaps.load() < 4 && presents.load() - capAt.load() <= 1)
            {
                ID3D12GraphicsCommandList *n = (ID3D12GraphicsCommandList *)(uintptr_t)cl->get_native();
                if (gmo::CaptureHudLess(n, tl.rt)) { frameCaps++; secCaps++; secAfterUi++; capList = cl; capDraws = 1; capFinalsN = 0; }
            }
        }
    }
    if ((uiPattern.load() && !g_shared.hudCaptureAfter) || drawnFrames.load() < 300) return;
    const bool af = uiPattern.load();                             // t8: HudCaptureAfterHud's way here -- counted for the log
    if (fullScreen && idxFull)
    {
        std::lock_guard<std::mutex> l(lk);
        int at = -1, old = 0;
        for (int i = 0; i < kIdxMarks; i++)
        {
            if (idxMark[i] == tl.rt) { at = i; break; }
            if (!idxMark[i] && at < 0) at = i;
            if (idxMark[i] && idxMarkAt[i] < idxMarkAt[old]) old = i;
        }
        if (at < 0) at = old;
        idxMark[at] = tl.rt; idxMarkAt[at] = presents.load();
        if (af) secAfMarks++;
        return;
    }
    if (fullScreen) { lastFull = tl.rt; lastFullAt = presents.load(); if (af) secAfMarks++; return; }
    ID3D12Resource *expect = tl.rt;
    if (!lastFull.compare_exchange_strong(expect, nullptr))
    {
        bool found = false;
        {
            std::lock_guard<std::mutex> l(lk);
            for (int i = 0; i < kIdxMarks; i++)
                if (idxMark[i] == tl.rt)
                {
                    found = presents.load() - idxMarkAt[i] <= 1;
                    idxMark[i] = nullptr;
                    break;
                }
        }
        if (!found) { if (af) secAfNoMark++; return; }
    }
    // t5: only a mark from this frame or the one before (recorded ahead of its Present) -- t4 kept marks for ever, and a
    // copy could land long after the pass that marked it (God of War Ragnarok hung once with it)
    else if (presents.load() - lastFullAt.load() > 1) { if (af) secAfOld++; return; }
    if (frameCaps.load() >= 4) { if (af) secAfMany++; return; }  // a few a frame at most
    ID3D12GraphicsCommandList *n = (ID3D12GraphicsCommandList *)(uintptr_t)cl->get_native();
    if (gmo::CaptureHudLess(n, tl.rt)) { frameCaps++; secCaps++; capRes = tl.rt; capList = cl; capDraws = 1; capAt = presents.load(); capFinalsN = 0; befList = cl; befExec = false; befNew = true; }
    else if (af) secAfFail++;
}
// t7: the game switches the target from render target to what its last pass reads it as -- the HUD is in it now: copied
// again right before that switch (ReShade calls this before the barrier is recorded), still a render target
static void on_barrier(command_list *cl, uint32_t count, const resource *res, const resource_usage *from, const resource_usage *to)
{
    if (!GameCmdList(cl)) return;    // 1.0.62: another device's list (e.g. a video player's)
    if (!On() || !res || !from || !to) return;
    for (int k = 0; k < 2; k++)
    {
        ID3D12Resource *lst = uiLast[k].load();
        if (!lst) continue;
        for (uint32_t i = 0; i < count; i++)
            if ((ID3D12Resource *)(uintptr_t)res[i].handle == lst)
            {
                if (Tracing()) { traceLines--; LOGI("BFI Presenter: HUD trace: frame %u list %p: HUD texture %d barrier 0x%x -> 0x%x", presents.load(), (void *)cl, k, (unsigned)from[i], (unsigned)to[i]); }
                uiLastState[k] = (uint32_t)to[i];
            }
    }
    if (uiSeenN)
    {
        std::lock_guard<std::mutex> l(lk);
        for (uint32_t i = 0; i < count; i++)
            for (int j = 0; j < uiSeenN; j++)
                if ((ID3D12Resource *)(uintptr_t)res[i].handle == uiSeen[j].r) uiSeen[j].state = (uint32_t)to[i];
    }
    if (Tracing())
        for (uint32_t i = 0; i < count; i++)
            for (int k = 0; k < 2; k++)
                if (uiCand[k].load() && (ID3D12Resource *)(uintptr_t)res[i].handle == uiCand[k].load())
                { traceLines--; LOGI("BFI Presenter: HUD trace: frame %u list %p: HUD texture candidate %d barrier 0x%x -> 0x%x", presents.load(), (void *)cl, k, (unsigned)from[i], (unsigned)to[i]); }
    for (int k = 0; k < 2; k++)
    {
    ID3D12Resource *u = uiCand[k].load();
    if (u)
        for (uint32_t i = 0; i < count; i++)
            if ((ID3D12Resource *)(uintptr_t)res[i].handle == u && (from[i] & resource_usage::render_target) == resource_usage::render_target &&
                (to[i] & resource_usage::render_target) != resource_usage::render_target)
            {
                ID3D12Resource *expect = u;
                if (!uiCand[k].compare_exchange_strong(expect, nullptr)) break;
                // t13: cleared and nothing drawn into it -- no HUD on the screen this frame (Oblivion hides it out of combat):
                // nothing to copy, and no stand-in mask either
                if (uiLogLeft.load() > 0 && g_running.load())
                {
                    uiLogLeft--;
                    LOGI("BFI Presenter: HUD capture: frame %u: HUD texture %d (%p) switched from render target after %u draws -- %s", presents.load(), k,
                         (void *)u, uiDraws.load(), uiDrawn[k].load() ? "copied" : "empty");
                }
                const bool again = uiAgain[k].exchange(false);
                dSw[k * 2 + (uiDrawn[k].load() ? 0 : 1)]++;
                if (!uiDrawn[k].exchange(false)) { if (k == 0 && uiPattern.load() && !again) { gmo::UiEmpty(); secUiEmpty++; } break; }
                // t25: the pattern only once something was drawn into such a texture -- God of War Ragnarok clears an 8-bit
                // target the frame's size once and switches it with nothing drawn: taken as the pattern, it switched the
                // capture its HUD needs off for the session (its HUD broken again since t14)
                if (Now() - uiDrawnT.load() > 0.004) uiDrawnFrames++;   // once a frame
                uiDrawnT = Now();
                if (!uiPattern.exchange(true)) LOGI("BFI Presenter: HUD capture: the game draws its HUD into a texture of its own (Unreal Engine's way) -- that is captured");
                if (gmo::CaptureUi((ID3D12GraphicsCommandList *)(uintptr_t)cl->get_native(), u, k)) { secUi++; uiCopied[k] = u; uiCopiedAt[k] = presents.load(); dCu[0]++; dUiThisFrame = true; }
                else dCu[1]++;
                uiLast[k] = u; uiLastState[k] = (uint32_t)to[i]; uiLastAt[k] = presents.load();
                break;
            }
    }
    ID3D12Resource *c = capRes.load();
    if (!c) return;
    for (uint32_t i = 0; i < count; i++)
        if ((ID3D12Resource *)(uintptr_t)res[i].handle == c && (from[i] & resource_usage::render_target) == resource_usage::render_target &&
            (to[i] & resource_usage::render_target) != resource_usage::render_target)
        {
            // t29: copied again at each switch with HUD drawn into it since (the last copy is the one used) -- 007 First Light
            // switches it after the HUD's first 23 draws and draws the rest (its text, 69 more) after switching it back
            const uint32_t nd = capDraws.exchange(0);
            if (nd == 0) return;
            if (presents.load() - capAt.load() > 1 || capFinalsN.load() >= 4) { capRes = nullptr; return; }
            capFinalsN++;
            if (capLogLeft.load() > 0 && g_running.load())
            {
                capLogLeft--;
                const D3D12_RESOURCE_DESC d = c->GetDesc();
                LOGI("BFI Presenter: HUD capture: frame %u: target %p (%llux%u, format %d) copied again after %u more draws (copy %d), switched from usage 0x%x to 0x%x",
                     presents.load(), (void *)c, (unsigned long long)d.Width, d.Height, (int)d.Format, nd, capFinalsN.load(), (unsigned)from[i], (unsigned)to[i]);
            }
            ID3D12GraphicsCommandList *n = (ID3D12GraphicsCommandList *)(uintptr_t)cl->get_native();
            if (gmo::CaptureHudFinal(n, c)) { secFinals++; finList = cl; finExec = false; finNew = true; }
            return;
        }
}
static bool on_clear(command_list *cl, resource_view rtv, const float *, uint32_t, const rect *)
{
    if (!GameCmdList(cl)) return false;    // 1.0.62: another device's list (e.g. a video player's)
    if (!On()) return false;
    ID3D12Resource *r = hp::ViewRes(rtv.handle);
    bool ours = false;
    for (UINT i = 0; i < g_bufCount; i++) if (g_virt[i] == r) ours = true;
    // t16: an 8-bit RGBA / BGRA target only -- a HUD texture with its own alpha. Directive 8020 also clears a frame-sized
    // R10G10B10A2 target each frame: taken as the HUD texture too, the copy was made anew at every switch between the two
    // formats, and the replaced ones (kept 5 s) filled video memory
    if (r && !ours && FrameSized(r))
    {
        const DXGI_FORMAT f = r->GetDesc().Format;
        const bool rgba8 = f == DXGI_FORMAT_B8G8R8A8_TYPELESS || f == DXGI_FORMAT_B8G8R8A8_UNORM || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
                           f == DXGI_FORMAT_R8G8B8A8_TYPELESS || f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        if (rgba8)
        {
            if (uiLogLeft.load() > 0 && g_running.load())
            {
                uiLogLeft--;
                LOGI("BFI Presenter: HUD capture: frame %u: HUD texture candidate %p cleared (%d this frame so far, format %d)", presents.load(),
                     (void *)r, uiCandN.load(), (int)f);
            }
            // the same texture cleared again: its place; else the next of two this frame
            DNote(r, true);
            int k = -1;
            for (int i = 0; i < 2; i++) if (uiCand[i].load() == r) k = i;
            if (k < 0) { k = uiCandN.load(); if (k > 1) { dClr[2]++; return false; } uiCandN = k + 1; }
            dClr[k]++;
            uiCand[k] = r; uiDrawn[k] = false; uiFloat[k] = false; uiDraws = 0; uiAgain[k] = false;
            uiSceneNext = true;
        }
    }
    return false;
}
// t20: the game's copy of its scene before the HUD textures are blended over it -- copied as well (the source is in
// COPY_SOURCE already; ReShade calls this before the game's copy is recorded)
static void Copy(command_list *cl, resource src, resource dst)
{
    if (!GameCmdList(cl)) return;                                    // 1.0.62: another device's list (Riven: a video player's D3D11 copy)
    if (On() && uiPattern.load())
    {
        ID3D12Resource *s0 = (ID3D12Resource *)(uintptr_t)src.handle, *d0 = (ID3D12Resource *)(uintptr_t)dst.handle;
        bool toBB = false;
        for (UINT i = 0; i < g_bufCount; i++) if (g_virt[i] == d0) toBB = true;
        if (Tracing()) { traceLines--; LOGI("BFI Presenter: HUD trace: frame %u list %p: copy %p -> %p%s", presents.load(), (void *)cl, (void *)s0, (void *)d0, toBB ? " (the back buffer)" : ""); }
        if (toBB && s0 && Now() - diagT > 5.0)
        {
            diagT = Now();
            ID3D12GraphicsCommandList *n = (ID3D12GraphicsCommandList *)(uintptr_t)cl->get_native();
            UiSeen copy[8]; int cn;
            { std::lock_guard<std::mutex> l(lk); cn = uiSeenN; for (int i = 0; i < cn; i++) copy[i] = uiSeen[i]; }
            for (int i = 0; i < cn && i < 7; i++) gmo::DiagRead(n, copy[i].r, copy[i].state, i, copy[i].draws);
            gmo::DiagRead(n, s0, 0x800, 7, 0);       // the game's last target, already a copy source (the check that reading back works)
        }
        if (toBB && s0 && FrameSized(s0))
            for (int k = 0; k < 2; k++)
            {
                ID3D12Resource *u = uiLast[k].exchange(nullptr);
                if (!u || presents.load() - uiLastAt[k].load() > 1 || uiCand[k].load() == u) continue;
                const uint32_t st = uiLastState[k].load();
                const bool ok = gmo::CaptureUi((ID3D12GraphicsCommandList *)(uintptr_t)cl->get_native(), u, k, st, true);
                if (lateLogLeft.load() > 0 && g_running.load())
                {
                    lateLogLeft--;
                    LOGI("BFI Presenter: HUD capture: frame %u: HUD texture %d (%p) copied again at the game's copy to the back buffer (its state 0x%x) -- %s",
                         presents.load(), k, (void *)u, (unsigned)st, ok ? "copied" : "not copied");
                }
            }
    }
    if (On() && g_shared.hudCaptureAfter)                           // 1.0.66 t9: the game's last target, copied to the back buffer
    {
        ID3D12Resource *s0 = (ID3D12Resource *)(uintptr_t)src.handle, *d0 = (ID3D12Resource *)(uintptr_t)dst.handle;
        bool toBB = false;
        for (UINT i = 0; i < g_bufCount; i++) if (g_virt[i] == d0) toBB = true;
        if (toBB && s0 && FrameSized(s0))
        {
            bool have = false;
            for (int i = 0; i < 4; i++) if (finals[i].load() == s0) have = true;
            if (!have) { const int k = finalsI.load(); finals[k & 3] = s0; finalsI = k + 1; }
        }
    }
    // 1.0.67: not with HudCaptureAfterHud -- its copies before the last draws go into the same copy as this scene copy, in the
    // game's last target's format; the two in turn remade it each second, and after 6 in 10 s the HUD capture paused for the
    // session (the Exodus demo, after about 45 minutes: its scene in 16-bit float, its last target in 10-bit)
    if (g_shared.hudCaptureAfter) return;
    if (!On() || !uiSceneNext.load() || !uiPattern.load()) return;
    if (gmo::SceneBad()) return;                                     // t36: found not to match the frame   // t25: only in a game that draws into its HUD texture
    ID3D12Resource *s = (ID3D12Resource *)(uintptr_t)src.handle, *d = (ID3D12Resource *)(uintptr_t)dst.handle;
    if (!FrameSized(s) || !FrameSized(d)) return;
    for (UINT i = 0; i < g_bufCount; i++) if (g_virt[i] == s || g_virt[i] == d) return;
    const DXGI_FORMAT f = s->GetDesc().Format;
    if (f == DXGI_FORMAT_B8G8R8A8_TYPELESS || f == DXGI_FORMAT_B8G8R8A8_UNORM || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
        f == DXGI_FORMAT_R8G8B8A8_TYPELESS || f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) return;
    if (!uiSceneNext.exchange(false)) return;
    const bool ok = gmo::CaptureHudLess((ID3D12GraphicsCommandList *)(uintptr_t)cl->get_native(), s, true);
    if (ok) secUiScene++;
    if (sceneLogLeft.load() > 0 && g_running.load())
    {
        sceneLogLeft--;
        LOGI("BFI Presenter: HUD capture: frame %u: the game's scene copied before its HUD textures are blended over it (%p, format %d) -- %s",
             presents.load(), (void *)s, (int)f, ok ? "copied" : "not copied");
    }
}
static bool on_copy(command_list *cl, resource src, resource dst) { Copy(cl, src, dst); return false; }
static bool on_copy_region(command_list *cl, resource src, uint32_t ss, const subresource_box *sb, resource dst, uint32_t ds, const subresource_box *db, filter_mode)
{
    if (ss == 0 && ds == 0 && !sb && !db) Copy(cl, src, dst);
    return false;
}
static bool on_draw(command_list *cl, uint32_t v, uint32_t n, uint32_t, uint32_t)
{
    if (!GameCmdList(cl)) return false;    // 1.0.62: another device's list (e.g. a video player's)
    if (On11()) { Draw11(cl, v == 3 && n <= 1); return false; }   // DX11: a full-screen triangle only (its HUD is quads)
    SeenDraw(cl);
    Draw(cl, (v == 3 || v == 4 || v == 6) && n <= 1); return false;
}
static bool on_draw_idx(command_list *cl, uint32_t idx, uint32_t inst, uint32_t, int32_t, uint32_t)
{
    if (!GameCmdList(cl)) return false;    // 1.0.62: another device's list (e.g. a video player's)
    if (On11()) { Draw11(cl, false); return false; }
    SeenDraw(cl);
    // 1.0.72: a full-screen triangle drawn indexed (3 indices, one instance) is a full-screen pass too (Hellraiser: its tone
    // mapping into the frame-sized target, then its HUD as 6-index quads into the same target -- the capture never saw the
    // pass and made no copy). Quads (6 indices) stay HUD draws.
    // t11: only where the viewport covers the target -- Hellraiser also draws a blurred box behind its HUD text as one
    // indexed triangle with a 380x90 viewport; taken as full-screen in t9-t10, it ended the HUD early or (recorded ahead of
    // the Present) was mistaken for part of it, and the copies after the HUD came from the next frame's scene: the HUD mask
    // covered 96-99% of a moving picture
    bool full = g_shared.hudCaptureIdx && idx == 3 && inst <= 1;   // t18: only with HudCaptureIndexedPasses (Exodus hung with it)
    if (full && tl.vpCl == cl && tl.rt)
    {
        const D3D12_RESOURCE_DESC d = tl.rt->GetDesc();
        full = tl.vpW >= 0.9f * (float)d.Width && tl.vpH >= 0.9f * (float)d.Height;
    }
    Draw(cl, full, full); return false;
}
static void on_viewports(command_list *cl, uint32_t first, uint32_t count, const viewport *vp)
{
    if (first != 0 || count == 0 || !vp) return;
    tl.vpCl = cl; tl.vpW = vp[0].width; tl.vpH = vp[0].height;
}
static bool on_indirect(command_list *cl, indirect_command type, resource, uint64_t, uint32_t, uint32_t)
{
    if (!GameCmdList(cl)) return false;    // 1.0.62: another device's list (e.g. a video player's)
    if (type != indirect_command::dispatch) { if (On11()) Draw11(cl, false); else Draw(cl, false); }
    return false;
}

// At the game's Present: a new frame; once in 10 s, how often it was captured.
static void Sync();
static bool UiTexture() { return uiPattern.load(); }   // 1.0.69: the HUD is taken from the game's own HUD texture now (the settings window)
static bool Tracing() { return traceLines.load() > 0 && presents.load() == traceFrame.load(); }
static void AtPresent()
{
    Sync();
    {
        // hud2: a trace of what touches the HUD texture in three frames (about 10, 30 and 60 s after the HUD is first seen)
        static uint32_t first = 0; static int n = 0;
        if (uiPattern.load() && !first) first = presents.load();
        const uint32_t at[3] = { 600, 1800, 3600 };
        if (first && n < 3 && presents.load() + 1 == first + at[n]) { traceFrame = presents.load() + 1; traceLines = 150; n++;
            LOGI("BFI Presenter: HUD trace: frame %u traced", presents.load() + 1); }
    }
    if (!enabled) return;
    // (t4: lastFull is no longer cleared here -- the next frame's lists can be recorded before this Present, and a mark
    // made there was lost: copies on 80-90% of frames in God of War Ragnarok)
    secFrames++;
    if (befNew.exchange(false)) { if (befExec.load()) secBefExec++; else secBefLate++; } else secNoBef++;
    if (finNew.exchange(false)) { if (finExec.load()) secFinExec++; else secFinLate++; } else secNoFin++;
    presents++;
    uiCandN = 0; uiRecopies = 0;
    { std::lock_guard<std::mutex> l(lk); uiSeenN = 0; }
    gmo::DiagMap();
    {
        // hud6: how often the game redraws its HUD texture -- in fewer than 60% of frames for 5 s: its last copy is kept longer
        static uint32_t wFr = 0, wCp = 0; static double wT = 0.0; static bool sparse = false; static int sLogs = 0;
        if (uiPattern.load()) { wFr++; if (dUiThisFrame.load()) wCp++; }
        const double tw = Now();
        if (wT == 0.0) wT = tw;
        if (tw - wT >= 5.0)
        {
            // hud7: kept for the session once seen (Returnal, looking at the ground: 2 redraws in 10 s -- its HUD unchanged)
            const bool sp = wFr >= 100 && wCp * 10 < wFr * 6;
            if (sp && !sparse)
            {
                sparse = true; uiSparseHc = true; gmo::SetUiSparse(true);
                if (sLogs++ < 10)
                    LOGI("BFI Presenter: HUD capture: the game redraws its HUD texture in %u of %u frames -- only when its HUD changes: its last copy is used until it draws "
                         "it again or clears it with nothing in it (it is still what's on screen) -- for this session", wCp, wFr);
            }
            wFr = 0; wCp = 0; wT = tw;
        }
    }
    if (uiPattern.load() && !dUiThisFrame.exchange(false)) dNoUiFrames++;
    {
        static double dT = 0.0; static int dLogs = 0;
        const double tn = Now();
        if (dT == 0.0) dT = tn;
        if (tn - dT >= 10.0)
        {
            dT = tn;
            uint32_t f[5]; gmo::CuFails(f);
            if (dLogs++ < 40)
            {
                LOGI("BFI Presenter: HUD diag, last 10 s: HUD texture clears taken as 0: %u, as 1: %u, past two: %u; switched with draws 0: %u, 1: %u, empty 0: %u, 1: %u; copies made %u, refused %u (off %u, busy %u, paused %u, remade %u, too soon %u); frames with the HUD pattern and no copy %u",
                     dClr[0].exchange(0), dClr[1].exchange(0), dClr[2].exchange(0), dSw[0].exchange(0), dSw[2].exchange(0), dSw[1].exchange(0), dSw[3].exchange(0),
                     dCu[0].exchange(0), dCu[1].exchange(0), f[0], f[1], f[2], f[3], f[4], dNoUiFrames.exchange(0));
                std::lock_guard<std::mutex> l(lk);
                for (int i = 0; i < dPtrN; i++)
                {
                    LOGI("BFI Presenter: HUD diag:   texture %p (%llux%u, format %d): cleared %u times, %u draws while it was the HUD texture", (void *)dPtr[i].r,
                         (unsigned long long)dPtr[i].w, dPtr[i].h, dPtr[i].f, dPtr[i].clears, dPtr[i].draws);
                }
            }
            std::lock_guard<std::mutex> l(lk);
            dPtrN = 0;
        }
    }
    if (g_running.load()) drawnFrames++;
    frameCaps = 0;
    const double t = Now();
    // 1.0.61: the HUD texture empty for 3 s -- the game's HUD isn't drawn there (Townfall draws into such a texture only in a
    // menu now and then, its HUD straight into the frame): back to the copies before and after the HUD, which were held off
    // while the pattern was on (its HUD moved with the scene from then on). Drawn into again, the pattern is back that frame.
    if (uiDrawnFrames.load() > 0) uiSinceFirst++;
    const bool uiSteady = uiDrawnFrames.load() >= 120 && uiDrawnFrames.load() * 2 >= uiSinceFirst.load();   // Townfall: its menu now and then only
    if (uiSparseHc.load()) {}   // hud7: not redrawn is not empty -- cleared with nothing drawn in it is (UiEmpty, at the switch)
    else if (uiPattern.load() && t - uiDrawnT.load() > 3.0 && uiSteady)
    {
        if (!uiSteadyLogged.exchange(true))
            LOGI("BFI Presenter: HUD capture: the game's HUD texture is empty now, but it drew its HUD there in %ld of %ld frames -- no HUD on "
                 "screen, the copies before and after a HUD stay off", uiDrawnFrames.load(), uiSinceFirst.load());
    }
    else if (uiPattern.load() && t - uiDrawnT.load() > 3.0)
    {
        uiPattern = false;
        static int fbLogs = 0;
        if (fbLogs++ < 10)
            LOGI("BFI Presenter: HUD capture: the game's HUD texture has stayed empty for 3 s -- the frame before and after its HUD is "
                 "captured again");
    }
    if (logT == 0.0) logT = t;
    if (t - logT >= 10.0)
    {
        if (logs < 30)
        {
            logs++;
            LOGI("BFI Presenter: HUD capture: last %.0f s: %u frames, %u copies of the frame before its HUD (%u of them before its last draws, with the HUD texture), %u after it, %u of the game's own HUD layer (%u empty, %u again after more was drawn into it), %u of its scene before that layer",
                 t - logT, secFrames.load(), secCaps.load(), secAfterUi.load(), secFinals.load(), secUi.load(), secUiEmpty.load(), secUiRecopies.load(), secUiScene.load());
            if (g_shared.hudCaptureAfter)
                LOGI("BFI Presenter: HUD capture, what's drawn after the HUD texture (test): on%s; last 10 s: %u draws into the game's last target (%d known), %u full-screen passes marked, %u draws after none, %u marks too old, %u past 4 a frame, %u copies refused",
                     uiPattern.load() ? "" : " (the HUD texture isn't captured now: the usual copies)", secAfFinalSeen.load(), std::min(finalsI.load(), 4), secAfMarks.load(), secAfNoMark.load(), secAfOld.load(), secAfMany.load(), secAfFail.load());
        }
        secAfFinalSeen = 0; secAfMarks = 0; secAfNoMark = 0; secAfOld = 0; secAfMany = 0; secAfFail = 0;
        if (secBefExec.load() + secBefLate.load() > 0)
            LOGI("BFI Presenter: HUD capture: at the Present, the copy before the HUD on the GPU already in %u frames, its list executed later in %u, none "
                 "made %u; the copy after it: already %u, later %u, none %u", secBefExec.load(), secBefLate.load(), secNoBef.load(), secFinExec.load(),
                 secFinLate.load(), secNoFin.load());
        secBefExec = secBefLate = secFinExec = secFinLate = secNoBef = secNoFin = 0;
        secFrames = 0; secCaps = 0; secAfterUi = 0; secFinals = 0; secUi = 0; secUiEmpty = 0; secUiRecopies = 0; secUiScene = 0; logT = t;
    }
}

// The events are registered once the capture is first wanted (the ini at start, or the settings window later) and kept
// until the add-on unloads; turned off, they return at once (On()).
static bool regd = false;
static void Events(bool on)
{
#ifdef _WIN64
    if (on == regd) return;
    regd = on;
    if (on)
    {
        reshade::register_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(on_bind_rt);
        reshade::register_event<reshade::addon_event::draw>(on_draw);
        reshade::register_event<reshade::addon_event::draw_indexed>(on_draw_idx);
        reshade::register_event<reshade::addon_event::bind_viewports>(on_viewports);
        reshade::register_event<reshade::addon_event::draw_or_dispatch_indirect>(on_indirect);
        reshade::register_event<reshade::addon_event::barrier>(on_barrier);
        reshade::register_event<reshade::addon_event::execute_command_list>(on_execute);
        reshade::register_event<reshade::addon_event::clear_render_target_view>(on_clear);
        reshade::register_event<reshade::addon_event::copy_resource>(on_copy);
        reshade::register_event<reshade::addon_event::copy_texture_region>(on_copy_region);
    }
    else
    {
        reshade::unregister_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(on_bind_rt);
        reshade::unregister_event<reshade::addon_event::draw>(on_draw);
        reshade::unregister_event<reshade::addon_event::draw_indexed>(on_draw_idx);
        reshade::unregister_event<reshade::addon_event::bind_viewports>(on_viewports);
        reshade::unregister_event<reshade::addon_event::draw_or_dispatch_indirect>(on_indirect);
        reshade::unregister_event<reshade::addon_event::barrier>(on_barrier);
        reshade::unregister_event<reshade::addon_event::execute_command_list>(on_execute);
        reshade::unregister_event<reshade::addon_event::clear_render_target_view>(on_clear);
        reshade::unregister_event<reshade::addon_event::copy_resource>(on_copy);
        reshade::unregister_event<reshade::addon_event::copy_texture_region>(on_copy_region);
    }
#else
    (void)on;
#endif
}
// At each Present: the settings window's choice (HudCapture) taken over
static void Sync()
{
#ifdef _WIN64
    const bool want = g_shared.hudCapture != 0;
    if (want == enabled) return;
    if (want) Events(true);
    enabled = want;
    LOGI("BFI Presenter: HUD capture %s", want ? "on (the HUD taken from the game's own drawing where it hands over none)" : "off");
#endif
}
static void Register(bool on)
{
#ifndef _WIN64
    (void)on;
    return;
#else
    if (on)
    {
        static bool read = false;
        if (!read) { read = true; enabled = GetPrivateProfileIntA("BFI", "HudCapture", 0, g_iniPath) != 0;
                     if (enabled) LOGI("BFI Presenter: HUD capture on (HudCapture=1): the frame before its HUD is taken from the game's own drawing"); }
        if (enabled) Events(true);
    }
    else Events(false);
#endif
}
} // namespace hc
