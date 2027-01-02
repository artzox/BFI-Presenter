// ============================================================================
// BFI Presenter -- HUD capture probe (1.0.60 test, DX12 and DX11, 64-bit): "Log how the game draws its HUD" in the settings window
//
// Copyright (C) 2026 artzox -- https://github.com/artzox/BFI-Presenter
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Frame warp's HUD layer needs the frame without its HUD. Games hand Streamline one mostly with DLSS frame generation
// on. Without it, the presenter could take one itself: most games draw the finished scene into the back buffer (or a
// texture its size) with a full-screen pass, then draw the HUD on top before presenting -- a copy of the back buffer
// between the two is the HUD-less picture. This probe only looks: when asked (a button in the settings window; t1 did it
// on its own every 10 s for the first minute) it records what the game's command lists of 3 frames, a second apart, do
// with the back buffer and textures its size (render targets bound, viewports, draws, clears, copies), in the order the
// lists are executed, and writes it to the log. Nothing is changed. Its draw events are registered at the first press;
// the render-target views are followed from the start (a view the game made before would be unknown), as for the HUD
// capture (dx/bfi_hudcap.h), which uses the same table.
// ============================================================================
#pragma once
#include <unordered_map>

namespace hp
{
using namespace reshade::api;

static std::atomic<bool> enabled{false};          // draw events registered (the first press)
static std::atomic<int> armed{0};                  // 0 off, 1 lists recorded (P0..P1, discarded), 2 collected (P1..P2)
static std::mutex lk;
static double t0 = 0.0, nextT = 0.0;
static std::atomic<int> left{0};                   // frames still to log
static std::atomic<int> done{0};                   // logged since the last press (the settings window)

struct Ev { uint8_t kind; uint32_t a, b; int tgt; };
// kind: 1 render targets bound (a count, tgt the first), 2 draw (a vertices, b instances), 3 indexed draw (a indices,
// b instances), 4 indirect (a count), 5 clear (tgt), 6 copy (a source tgt, tgt destination), 7 viewport (a w, b h),
// 8 region copy (a source tgt, tgt destination), 9 dispatch
struct Res { uint64_t r; UINT w, h; int fmt; };
static std::atomic<uint64_t> bb11{0};              // DX11: the game's back buffer this frame
struct ListRec { std::vector<Ev> ev; int cur = -1; };
static std::unordered_map<uint64_t, ID3D12Resource *> rtvs;   // render-target views -> their resource
static std::unordered_map<command_list *, ListRec> lists;
static std::vector<std::pair<int, std::vector<Ev>>> frame;     // the lists executed P1..P2, in order, with their number
static std::vector<Res> table;                                 // resources seen (other than the back buffers)
static int executed = 0;

// -1 none; 100 + i the back buffer i; else an index into table. DX12: the resource's ID3D12Resource; DX11 (1.0.60): any
// resource handle, described through ReShade's device
static int Tgt(uint64_t r)
{
    if (!r) return -1;
    if (g_dx11.load()) { if (r == bb11.load()) return 100; }
    else for (UINT i = 0; i < g_bufCount; i++) if ((uint64_t)(uintptr_t)g_virt[i] == r) return 100 + (int)i;
    for (size_t i = 0; i < table.size(); i++) if (table[i].r == r) return (int)i;
    // t41: described through the resource itself (COM) -- a DX11 game can have a D3D12 device as well (DLSS, a mod's
    // proxy), and asking ReShade's device for it crashed God of War (2018) twice (t39, t40)
    IUnknown *u = (IUnknown *)(uintptr_t)r;
    // and only when it looks like an object: readable, with a readable table of functions in a loaded module
    auto readable = [](const void *p) {
        MEMORY_BASIC_INFORMATION mi = {};
        if (!p || !VirtualQuery(p, &mi, sizeof(mi)) || mi.State != MEM_COMMIT) return false;
        return (mi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_WRITECOPY)) != 0 &&
               !(mi.Protect & (PAGE_GUARD | PAGE_NOACCESS));
    };
    if (!readable(u) || !readable(*(void **)u) || !readable(**(void ***)u)) return -2;
    ID3D11Texture2D *t11 = nullptr; ID3D12Resource *t12 = nullptr;
    struct { UINT w, h; int f; } d = { 0, 0, -1 };
    if (SUCCEEDED(u->QueryInterface(__uuidof(ID3D11Texture2D), (void **)&t11)) && t11)
    { D3D11_TEXTURE2D_DESC dd; t11->GetDesc(&dd); d = { dd.Width, dd.Height, (int)dd.Format }; t11->Release(); }
    else if (SUCCEEDED(u->QueryInterface(__uuidof(ID3D12Resource), (void **)&t12)) && t12)
    {
        const D3D12_RESOURCE_DESC dd = t12->GetDesc(); t12->Release();
        if (dd.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D) return -2;
        d = { (UINT)dd.Width, dd.Height, (int)dd.Format };
    }
    else return -2;
    table.push_back({ r, d.w, d.h, d.f });
    return (int)table.size() - 1;
}
static int TgtView(uint64_t view)
{
    // the views the game made, followed from the start (init_resource_view, either API)
    auto it = rtvs.find(view);
    return it == rtvs.end() ? -3 : Tgt((uint64_t)(uintptr_t)it->second);
}
static void Push(command_list *cl, const Ev &e)
{
    ListRec &l = lists[cl];
    if (l.ev.size() < 6000) l.ev.push_back(e);
}

static void on_init_view(device *, resource res, resource_usage usage, const resource_view_desc &, resource_view view)
{
    if (usage != resource_usage::render_target || !res.handle) return;
    std::lock_guard<std::mutex> l(lk);
    if (rtvs.size() > 200000) rtvs.clear();
    rtvs[view.handle] = (ID3D12Resource *)(uintptr_t)res.handle;
}
static inline bool On() { return armed.load(std::memory_order_relaxed) != 0; }
// the resource of a render-target view (the HUD capture too)
static ID3D12Resource *ViewRes(uint64_t view)
{
    std::lock_guard<std::mutex> l(lk);
    auto it = rtvs.find(view);
    return it == rtvs.end() ? nullptr : it->second;
}
static void on_bind_rt(command_list *cl, uint32_t count, const resource_view *rv, resource_view)
{
    if (!GameCmdList(cl)) return;    // 1.0.62: another device's list (e.g. a video player's)
    if (!On()) return;
    std::lock_guard<std::mutex> l(lk);
    const int t = (count && rv) ? TgtView(rv[0].handle) : -1;
    lists[cl].cur = t;
    Push(cl, { 1, count, 0, t });
}
static void on_viewports(command_list *cl, uint32_t first, uint32_t count, const viewport *vp)
{
    if (!GameCmdList(cl)) return;    // 1.0.62: another device's list (e.g. a video player's)
    if (!On() || first != 0 || !count || !vp) return;
    std::lock_guard<std::mutex> l(lk);
    Push(cl, { 7, (uint32_t)vp[0].width, (uint32_t)vp[0].height, -1 });
}
static bool on_draw(command_list *cl, uint32_t v, uint32_t n, uint32_t, uint32_t)
{
    if (!GameCmdList(cl)) return false;    // 1.0.62: another device's list (e.g. a video player's)
    if (!On()) return false;
    std::lock_guard<std::mutex> l(lk);
    Push(cl, { 2, v, n, lists[cl].cur });
    return false;
}
static bool on_draw_idx(command_list *cl, uint32_t i, uint32_t n, uint32_t, int32_t, uint32_t)
{
    if (!GameCmdList(cl)) return false;    // 1.0.62: another device's list (e.g. a video player's)
    if (!On()) return false;
    std::lock_guard<std::mutex> l(lk);
    Push(cl, { 3, i, n, lists[cl].cur });
    return false;
}
static bool on_indirect(command_list *cl, indirect_command type, resource, uint64_t, uint32_t count, uint32_t)
{
    if (!GameCmdList(cl)) return false;    // 1.0.62: another device's list (e.g. a video player's)
    if (!On()) return false;
    std::lock_guard<std::mutex> l(lk);
    Push(cl, { type == indirect_command::dispatch ? (uint8_t)9 : (uint8_t)4, count, 0, lists[cl].cur });
    return false;
}
static bool on_clear(command_list *cl, resource_view rtv, const float *, uint32_t, const rect *)
{
    if (!GameCmdList(cl)) return false;    // 1.0.62: another device's list (e.g. a video player's)
    if (!On()) return false;
    std::lock_guard<std::mutex> l(lk);
    Push(cl, { 5, 0, 0, TgtView(rtv.handle) });
    return false;
}
static bool on_copy(command_list *cl, resource src, resource dst)
{
    if (!GameCmdList(cl)) return false;    // 1.0.62: another device's list (e.g. a video player's)
    if (!On()) return false;
    std::lock_guard<std::mutex> l(lk);
    Push(cl, { 6, (uint32_t)Tgt(src.handle), 0, Tgt(dst.handle) });
    return false;
}
static bool on_copy_region(command_list *cl, resource src, uint32_t, const subresource_box *, resource dst, uint32_t, const subresource_box *, filter_mode)
{
    if (!GameCmdList(cl)) return false;    // 1.0.62: another device's list (e.g. a video player's)
    if (!On()) return false;
    std::lock_guard<std::mutex> l(lk);
    Push(cl, { 8, (uint32_t)Tgt(src.handle), 0, Tgt(dst.handle) });
    return false;
}
static void on_reset(command_list *cl)
{
    if (!GameCmdList(cl)) return;    // 1.0.62: another device's list (e.g. a video player's)
    if (!On()) return;
    std::lock_guard<std::mutex> l(lk);
    auto it = lists.find(cl);
    if (it != lists.end()) { it->second.ev.clear(); it->second.cur = -1; }
}
static void on_execute(command_queue *, command_list *cl)
{
    if (!GameCmdList(cl)) return;    // 1.0.62: another device's list (e.g. a video player's)
    const int a = armed.load();
    if (!a) return;
    std::lock_guard<std::mutex> l(lk);
    auto it = lists.find(cl);
    executed++;
    if (it == lists.end()) return;
    if (a == 2 && !it->second.ev.empty()) frame.push_back({ executed, std::move(it->second.ev) });
    it->second.ev.clear(); it->second.cur = -1;
}

static void TgtName(int t, char *b, size_t n)
{
    if (t >= 100) snprintf(b, n, "BB%d", t - 100);
    else if (t >= 0 && t < (int)table.size()) snprintf(b, n, "#%d:%ux%u/%d", t, table[t].w, table[t].h, table[t].fmt);   // t17: #n the same texture
    else snprintf(b, n, t == -3 ? "?view" : t == -2 ? "buffer" : "none");
}
// Is target t the back buffer or the size of it?
static bool Full(int t)
{
    if (t >= 100) return true;
    const UINT w = g_dx11.load() && g_srcW ? g_srcW : (UINT)g_desc.Width, h = g_dx11.load() && g_srcH ? g_srcH : g_desc.Height;
    return t >= 0 && t < (int)table.size() && table[t].w == w && table[t].h == h;
}

// The frame collected: each list that touches the back buffer or a texture its size, in execution order; runs of draws
// into the same target are folded ("37 draws idx 6-1200 x1").
static void Dump(double at)
{
    LOGI("BFI Presenter: HUD probe, frame %d of 3 (%.0f s after the press): %d lists executed in the frame, %zu recorded; back buffer %ux%u format %d",
         3 - left.load() + 1, at, executed, frame.size(), g_desc.Width, g_desc.Height, (int)StageFormat());
    int shown = 0;
    for (auto &fl : frame)
    {
        bool touches = false;
        for (auto &e : fl.second) if (Full(e.tgt) || (e.kind == 6 || e.kind == 8 ? Full((int)e.a) : false)) { touches = true; break; }
        if (!touches) continue;
        if (++shown > 12) { LOGI("BFI Presenter: HUD probe: (more lists left out)"); break; }
        std::string line, last; int again = 0;
        char b[160], tn[40], sn[40];
        size_t i = 0;
        const auto &ev = fl.second;
        uint32_t vpW = 0, vpH = 0;
        while (i < ev.size())
        {
            const Ev &e = ev[i];
            if (e.kind == 2 || e.kind == 3 || e.kind == 4 || e.kind == 9)
            {
                // a run of draws into the same target
                size_t j = i; uint32_t mn = UINT_MAX, mx = 0, inst = 0, nd = 0, full3 = 0, ind = 0, disp = 0;
                while (j < ev.size() && (ev[j].kind == 2 || ev[j].kind == 3 || ev[j].kind == 4 || ev[j].kind == 9) && ev[j].tgt == e.tgt)
                {
                    if (ev[j].kind == 9) disp++; if (ev[j].kind == 4) ind++;
                    mn = std::min(mn, ev[j].a); mx = std::max(mx, ev[j].a); inst = std::max(inst, ev[j].b); nd++;
                    if (ev[j].kind == 2 && (ev[j].a == 3 || ev[j].a == 4 || ev[j].a == 6) && ev[j].b <= 1) full3++;
                    j++;
                }
                TgtName(e.tgt, tn, sizeof(tn));
                if (!Full(e.tgt) && e.tgt >= 0) { i = j; continue; }      // draws into smaller targets: left out
                snprintf(b, sizeof(b), " | %u %s%s %u-%u x%u%s%s", nd, e.kind == 3 ? "draws idx" : e.kind == 4 ? "indirect" : e.kind == 9 ? "dispatch" : "draws",
                         "", mn, mx, inst, full3 ? (std::string(" (") + std::to_string(full3) + " full-screen-like)").c_str() : "", "");
                if (again) line += " (x" + std::to_string(again + 1) + ")";
                again = 0; last.clear();
                line += b;
                if (disp + ind) line += " (" + std::to_string(ind) + " indirect draws, " + std::to_string(disp) + " indirect dispatches)";
                i = j;
                continue;
            }
            if (e.kind == 1) { TgtName(e.tgt, tn, sizeof(tn)); snprintf(b, sizeof(b), " | RT %s%s", tn, e.a > 1 ? (" +" + std::to_string(e.a - 1)).c_str() : ""); }
            else if (e.kind == 7) { if (e.a == vpW && e.b == vpH) { i++; continue; } vpW = e.a; vpH = e.b; snprintf(b, sizeof(b), " | vp %ux%u", e.a, e.b); }
            else if (e.kind == 5) { TgtName(e.tgt, tn, sizeof(tn)); snprintf(b, sizeof(b), " | clear %s", tn); }
            else { TgtName((int)e.a, sn, sizeof(sn)); TgtName(e.tgt, tn, sizeof(tn)); snprintf(b, sizeof(b), " | %s %s -> %s", e.kind == 6 ? "copy" : "copy region", sn, tn); }
            // t69: the same step many times over (small textures copied, targets with no name) once, with how often
            if (e.kind != 7 && last == b) { again++; i++; continue; }
            if (again) line += " (x" + std::to_string(again + 1) + ")";
            again = 0; last = e.kind == 7 ? "" : b;
            line += b;
            i++;
        }
        // in pieces (the log line is capped; 1.0.80 t69: 8 of them left out the very end of a DX11 frame, where the HUD is)
        for (size_t at2 = 0, part = 0; at2 < line.size() && part < 40; at2 += 380, part++)
            LOGI("BFI Presenter: HUD probe: list #%d%s%s", fl.first, part ? " (cont.)" : ":", line.substr(at2, 380).c_str());
    }
    if (!shown) LOGI("BFI Presenter: HUD probe: no list touched the back buffer or a texture its size");
}

// At the game's Present (the game's thread).
static void AtPresent()
{
    if (!enabled.load() || left.load() <= 0) return;
    const double t = Now();
    const int a = armed.load();
    if (a == 0)
    {
        if (t < nextT) return;
        std::lock_guard<std::mutex> l(lk);
        for (auto &kv : lists) { kv.second.ev.clear(); kv.second.cur = -1; }
        frame.clear(); executed = 0;
        armed = 1;
        return;
    }
    if (a == 1)
    {
        std::lock_guard<std::mutex> l(lk);
        frame.clear(); executed = 0;
        if (g_dx11.load()) for (auto &kv : lists) { kv.second.ev.clear(); kv.second.cur = -1; }   // DX11: from this Present on
        armed = 2;
        return;
    }
    armed = 0;
    std::lock_guard<std::mutex> l(lk);
    if (g_dx11.load())
    {
        // DX11: the immediate context's work is never "executed" as a list -- what it recorded this frame, after the
        // deferred lists it ran (their place among its own work isn't known)
        for (auto &kv : lists)
            if (!kv.second.ev.empty()) { executed++; frame.push_back({ executed, std::move(kv.second.ev) }); }
    }
    Dump(t - t0);
    frame.clear(); table.clear(); executed = 0;
    for (auto &kv : lists) { kv.second.ev.clear(); kv.second.cur = -1; }
    nextT = t + 1.0;
    if (--left <= 0) LOGI("BFI Presenter: HUD probe: done");
    done++;
}

// The settings window's button: 3 frames, a second apart, from the next Present.
static void Start()
{
#ifdef _WIN64
    if (!enabled.exchange(true))
    {
        reshade::register_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(on_bind_rt);
        reshade::register_event<reshade::addon_event::bind_viewports>(on_viewports);
        reshade::register_event<reshade::addon_event::draw>(on_draw);
        reshade::register_event<reshade::addon_event::draw_indexed>(on_draw_idx);
        reshade::register_event<reshade::addon_event::draw_or_dispatch_indirect>(on_indirect);
        reshade::register_event<reshade::addon_event::clear_render_target_view>(on_clear);
        reshade::register_event<reshade::addon_event::copy_resource>(on_copy);
        reshade::register_event<reshade::addon_event::copy_texture_region>(on_copy_region);
        reshade::register_event<reshade::addon_event::reset_command_list>(on_reset);
        reshade::register_event<reshade::addon_event::execute_command_list>(on_execute);
    }
    t0 = Now(); nextT = 0.0; done = 0;
    left = 3;
    LOGI("BFI Presenter: HUD probe started (settings window): 3 frames, a second apart");
#endif
}
static bool Running() { return left.load() > 0; }
static void SetBB11(uint64_t r) { bb11 = r; }
static int Done() { return done.load(); }

static void Register(bool on)
{
#ifndef _WIN64
    return;
#else
    if (on) reshade::register_event<reshade::addon_event::init_resource_view>(on_init_view);
    else
    {
        reshade::unregister_event<reshade::addon_event::init_resource_view>(on_init_view);
        if (enabled.exchange(false))
        {
            reshade::unregister_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(on_bind_rt);
            reshade::unregister_event<reshade::addon_event::bind_viewports>(on_viewports);
            reshade::unregister_event<reshade::addon_event::draw>(on_draw);
            reshade::unregister_event<reshade::addon_event::draw_indexed>(on_draw_idx);
            reshade::unregister_event<reshade::addon_event::draw_or_dispatch_indirect>(on_indirect);
            reshade::unregister_event<reshade::addon_event::clear_render_target_view>(on_clear);
            reshade::unregister_event<reshade::addon_event::copy_resource>(on_copy);
            reshade::unregister_event<reshade::addon_event::copy_texture_region>(on_copy_region);
            reshade::unregister_event<reshade::addon_event::reset_command_list>(on_reset);
            reshade::unregister_event<reshade::addon_event::execute_command_list>(on_execute);
        }
    }
#endif
}
} // namespace hp
