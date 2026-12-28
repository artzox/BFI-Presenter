// ============================================================================
// BFI Presenter -- the game's frame from before ReShade's effects (FrameWarpStillBeforeEffects, 1.0.48)
//
// Copyright (C) 2026 artzox -- https://github.com/artzox/BFI-Presenter
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Frame warp keeps still what stands still on the screen (a HUD, text, a crosshair): pixels unchanged from the frame
// before that the scene's motion doesn't explain. It looked for them in the finished frame -- ReShade's effects on it.
// A CRT shader's pre-blur and glow spread the moving scene into a HUD's pixels, so the HUD changed a little every frame
// and was moved with the scene: it broke up on filled flashes (Onimusha: Way of the Sword with CRT-Standalone).
//
// At reshade_begin_effects the back buffer -- the game's frame before the effects -- is copied (on ReShade's command
// list for the frame, before its effects). At the game's Present it is copied on with the frame into the presenter's
// slot (g_pre[s], next to g_stage[s]), and the presenter's still test reads it there. Direct3D 12 and 11, 64-bit;
// Direct3D 9, OpenGL and 32-bit games keep the test on the finished frame.
// ============================================================================
#pragma once

namespace pfx
{
using namespace reshade::api;

static ID3D12Resource  *clean12 = nullptr;     // Direct3D 12: this frame before the effects (the game's queue writes it)
static ID3D11Texture2D *clean11 = nullptr;     // Direct3D 11: likewise (the game's immediate context)
static bool captured = false;                  // copied since the last Present (the game's thread)
static bool logged = false;
static ID3D12Resource  *win12 = nullptr;       // while ReShade's window is open: the frame with the effects, before the window (1.0.77)
static ID3D11Texture2D *win11 = nullptr;
static bool winCaptured = false;

// ReShade's own window open (1.0.49-t8): it is drawn after the effects, so only the finished frames have it -- the still
// test then looks there too (t2-t7 always did: twice the work on every moved flash, missed refreshes -- dark flashes).
static std::atomic<bool> overlayOpen{false};
static bool on_open_overlay(effect_runtime *, bool open, input_source) { overlayOpen = open; return false; }
static bool OverlayOpen() { return overlayOpen.load(); }

static bool Wanted()
{
#ifndef _WIN64
    return false;                              // 32-bit: ReShade's back buffer call has another return convention there
#else
    // (not while frame warp waits -- the game's frame rate outside its range: nothing is moved, so nothing needs it; 1.0.50)
    return g_shared.frameWarp && !lpause::hold.load() && g_shared.warpStillPre && g_active.load() && (g_status.warpOn != 1 || g_status.ipCan);
#endif
}

// effect_runtime::get_back_buffer returns its resource by value: MSVC hands it back through a hidden pointer after
// `this`, MinGW in a register -- called through the vtable with the pointer, as ReShade (MSVC-built) expects.
static resource BackBuffer(effect_runtime *rt, uint32_t index)
{
    typedef resource *(*Fn)(effect_runtime *self, resource *ret, uint32_t index);
    resource r = {};
    void **vt = *reinterpret_cast<void ***>(rt);
    reinterpret_cast<Fn>(vt[5])(rt, &r, index);
    return r;
}

static void Release()
{
    if ((clean12 || win12) && g_gameFence && g_gameFenceVal) WaitFence(g_gameFence, g_gameFenceVal, g_gameFenceEvent);
    SafeRelease(clean12);
    SafeRelease(clean11);
    SafeRelease(win12);
    SafeRelease(win11);
    captured = false; winCaptured = false;
}

// ReShade draws on a copy of its own in these formats (and with MSAA): the back buffer isn't the finished frame then.
static bool NoAlpha(DXGI_FORMAT f) { return f == DXGI_FORMAT_B8G8R8X8_UNORM || f == DXGI_FORMAT_B8G8R8X8_TYPELESS || f == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB; }
// The back buffer copied into to12 / to11 on ReShade's command list (st: the state ReShade has it in there).
static bool Copy(effect_runtime *rt, command_list *cmd, ID3D12Resource *&to12, ID3D11Texture2D *&to11, D3D12_RESOURCE_STATES st, const wchar_t *name, bool window)
{
    void *native = reinterpret_cast<void *>(rt->get_native());
    const resource bbr = BackBuffer(rt, rt->get_current_back_buffer_index());
    if (!bbr.handle) return false;
    if (g_dx11.load())
    {
        if (!IsGame11(native)) return false;
        ID3D11Texture2D *bb = reinterpret_cast<ID3D11Texture2D *>(bbr.handle);
        ID3D11DeviceContext *ctx = reinterpret_cast<ID3D11DeviceContext *>(cmd->get_native());
        if (!ctx || !g_dev11) return false;
        D3D11_TEXTURE2D_DESC d = {};
        bb->GetDesc(&d);
        if (window && (d.SampleDesc.Count > 1 || NoAlpha(d.Format))) return false;
        D3D11_TEXTURE2D_DESC cd = {};
        if (to11) to11->GetDesc(&cd);
        if (!to11 || cd.Width != d.Width || cd.Height != d.Height || cd.Format != d.Format)
        {
            SafeRelease(to11);
            D3D11_TEXTURE2D_DESC nd = d;
            nd.SampleDesc.Count = 1; nd.SampleDesc.Quality = 0; nd.MipLevels = 1; nd.ArraySize = 1;
            nd.Usage = D3D11_USAGE_DEFAULT; nd.BindFlags = D3D11_BIND_SHADER_RESOURCE; nd.CPUAccessFlags = 0; nd.MiscFlags = 0;
            if (FAILED(g_dev11->CreateTexture2D(&nd, nullptr, &to11))) { to11 = nullptr; return false; }
        }
        if (d.SampleDesc.Count > 1) ctx->ResolveSubresource(to11, 0, bb, 0, d.Format);
        else                        ctx->CopyResource(to11, bb);
    }
    else
    {
        if (native != (void *)g_sc) return false;
        ID3D12Resource *bb = reinterpret_cast<ID3D12Resource *>(bbr.handle);
        ID3D12GraphicsCommandList *nl = reinterpret_cast<ID3D12GraphicsCommandList *>(cmd->get_native());
        if (!nl || !g_device) return false;
        const D3D12_RESOURCE_DESC d = bb->GetDesc();
        if (d.SampleDesc.Count > 1 || (window && NoAlpha(d.Format))) return false;
        if (to12)
        {
            const D3D12_RESOURCE_DESC cd = to12->GetDesc();
            if (cd.Width != d.Width || cd.Height != d.Height || cd.Format != d.Format)
            {
                if (g_gameFence && g_gameFenceVal) WaitFence(g_gameFence, g_gameFenceVal, g_gameFenceEvent);
                SafeRelease(to12);
            }
        }
        if (!to12)
        {
            D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC rd = d;
            rd.Flags = D3D12_RESOURCE_FLAG_NONE; rd.MipLevels = 1; rd.DepthOrArraySize = 1;
            if (FAILED(g_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&to12))))
            { to12 = nullptr; return false; }
            to12->SetName(name);
        }
        gt::Mark(nl, gt::Q_PFX0);
        D3D12_RESOURCE_BARRIER b[2] = { Transition(bb, st, D3D12_RESOURCE_STATE_COPY_SOURCE),
                                        Transition(to12, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST) };
        nl->ResourceBarrier(2, b);
        nl->CopyResource(to12, bb);
        b[0] = Transition(bb, D3D12_RESOURCE_STATE_COPY_SOURCE, st);
        b[1] = Transition(to12, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
        nl->ResourceBarrier(2, b);
        gt::Mark(nl, gt::Q_PFX1);
    }
    return true;
}

static void on_begin(effect_runtime *rt, command_list *cmd, resource_view, resource_view)
{
    if (!Wanted() || !rt || !cmd) return;
    // Only with an effect on: without one the finished frame is the same picture (checked every 60 frames)
    {
        static int on = -1;
        static unsigned n = 0;
        if (on < 0 || (n++ % 60) == 0)
        {
            int k = 0;
            rt->enumerate_techniques(nullptr, [&](effect_runtime *r, effect_technique t) { if (r->get_technique_state(t)) k++; });
            on = k;
        }
        if (on == 0) return;
    }
    if (!Copy(rt, cmd, clean12, clean11, D3D12_RESOURCE_STATE_RENDER_TARGET, L"BFI frame before ReShade's effects", false)) return;
    captured = true;
    if (!logged) { logged = true; LOGI("BFI Presenter: frame warp: what stands still is found in the frame from before ReShade's effects"); }
}

// 1.0.77: ReShade's window. It is drawn after the effects, see-through, over a moving scene: its pixels change with what is
// behind them, so the still test missed most of it, and with the HUD capture (whose layer has only the game's own HUD) all
// of it moved with the scene. While it is open, the frame is copied right before ReShade draws it (reshade_overlay: the
// effects are on it, ReShade's windows are not yet; the back buffer is in the present state there). At Present that copy goes
// into the slot instead of the one from before the effects: where the finished frame differs from it, it is a window --
// never moved -- and the scene next to it is taken from the copy (the main shader, flags & 134217728).
static void on_overlay(effect_runtime *rt)
{
    static double closedT = 0.0;
    if (!OverlayOpen() || !Wanted() || !rt)
    {
        winCaptured = false;
        if ((win12 || win11) && closedT == 0.0) closedT = Now();
        if ((win12 || win11) && Now() - closedT > 5.0)         // closed for 5 s: its memory back (33 MB at 4K)
        {
            if (win12 && g_gameFence && g_gameFenceVal) WaitFence(g_gameFence, g_gameFenceVal, g_gameFenceEvent);
            SafeRelease(win12); SafeRelease(win11); closedT = 0.0;
        }
        return;
    }
    closedT = 0.0;
    command_queue *q = rt->get_command_queue();
    command_list *cmd = q ? q->get_immediate_command_list() : nullptr;
    if (!cmd) return;
    if (!Copy(rt, cmd, win12, win11, D3D12_RESOURCE_STATE_PRESENT, L"BFI frame before ReShade's window", true)) return;
    winCaptured = true;
    static bool told = false;
    if (!told) { told = true; LOGI("BFI Presenter: frame warp: ReShade's window open -- kept still, found with the frame from before it is drawn"); }
}

static UINT64 Bytes12() { return ResBytes(clean12) + ResBytes(win12); }
// At the game's Present: this frame's copy from before the effects, without taking it (the HUD mask pass, before the copy).
static ID3D12Resource *Peek12() { return (captured && Wanted() && !g_dx11.load()) ? clean12 : nullptr; }
// At the game's Present: this frame's copy for the slot, once (null if there is none this frame); *window: the one from right
// before ReShade's window, else the one from before the effects.
// 1.0.80 t13: this frame's two copies handed over to be released later (frame warp waits for a load, gmo::LetGo)
static void TakeAway(ID3D12Resource *&a, ID3D12Resource *&b) { a = clean12; b = win12; clean12 = win12 = nullptr; captured = winCaptured = false; }
static ID3D12Resource *Take12(bool *window)
{
    const bool c = captured, w = winCaptured; captured = winCaptured = false; *window = w;
    return (!Wanted() || g_dx11.load()) ? nullptr : w ? win12 : c ? clean12 : nullptr;
}
static ID3D11Texture2D *Take11(bool *window)
{
    const bool c = captured, w = winCaptured; captured = winCaptured = false; *window = w;
    return (!Wanted() || !g_dx11.load()) ? nullptr : w ? win11 : c ? clean11 : nullptr;
}

static void on_destroy_rt(effect_runtime *) { Release(); }

static void Register(bool on)
{
    if (on)
    {
        reshade::register_event<reshade::addon_event::reshade_begin_effects>(on_begin);
        reshade::register_event<reshade::addon_event::destroy_effect_runtime>(on_destroy_rt);
        reshade::register_event<reshade::addon_event::reshade_open_overlay>(on_open_overlay);
        reshade::register_event<reshade::addon_event::reshade_overlay>(on_overlay);
    }
    else
    {
        reshade::unregister_event<reshade::addon_event::reshade_begin_effects>(on_begin);
        reshade::unregister_event<reshade::addon_event::destroy_effect_runtime>(on_destroy_rt);
        reshade::unregister_event<reshade::addon_event::reshade_open_overlay>(on_open_overlay);
        reshade::unregister_event<reshade::addon_event::reshade_overlay>(on_overlay);
    }
}
}   // namespace pfx
