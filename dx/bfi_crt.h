// ============================================================================
// BFI Presenter -- CRT-Standalone's mask and scanlines after frame warp (CrtStandaloneHandoff, 1.0.49 test)
//
// Copyright (C) 2026 artzox -- https://github.com/artzox/BFI-Presenter
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Frame warp moves the finished frame, CRT-Standalone's mask and scanlines included. Moved by different amounts over
// the screen (the game's motion, the measured grid), the fine pattern drifts in and out of step with the pixels:
// curved bands of moire, in the sky above all (Onimusha: Way of the Sword). With BFI_PRESENTER_HANDOFF=1 in the shader,
// CRT-Standalone stops its main pass before the CRT gamma decode; the presenter draws the rest of that pass after
// frame warp, before the strobe: mask, scanlines, spot size, beam bloom, re-encode, brightboost, vignette, corner
// shadow, halation and glow added. The code is CRT-Standalone's own, copied by tools/crt-handoff/gen_crt_hlsl.py into
// dx/bfi_crt_gen.h; its settings are read from the shader every frame, so they stay in the shader's own window.
//
//   Game's thread, reshade_finish_effects: the shader's preprocessor switches and uniforms, and its halation and glow
//   textures (ReShade's resources, this frame's).
//   Game's thread, Present: those textures copied with the frame into its staging slot (as the frame from before the
//   effects, g_pre).
//   Presenter: a second build of its main shader with the CRT code in (compiled on a thread of its own when the
//   switches change), drawn instead of the plain one while the hand-off is on; t7-t9 the slot's textures, b1 the settings.
// Direct3D 12, 64-bit, PIPELINE 0, ENABLE_SCANLINE_SS=0.
// ============================================================================
#pragma once
#include "bfi_crt_gen.h"

namespace crt
{
using namespace reshade::api;

static const char *const kEffect = "CRT-Standalone.fx";
static const char *const kTexName[3] = { "crt_halation_v_tex", "crt_glow_v_tex", "crt_glow_wide_v_tex" };

// The shader's switches the copied code depends on, with CRT-Standalone 1.7.0's defaults (used when the preset doesn't set
// them: ReShade only reports the definitions set in the preset or globally).
struct Def { const char *name; int def; };
static const Def kDefs[] = {
    { "BFI_PRESENTER_HANDOFF", 0 }, { "PIPELINE", 0 }, { "ENABLE_MASK", 1 }, { "ENABLE_BEAM_MODULATION", 1 },
    { "ENABLE_HALATION", 1 }, { "ENABLE_GLOW", 1 }, { "ENABLE_VIGNETTE", 1 }, { "ENABLE_CORNER_ROUND", 0 },
    { "ENABLE_BURNIN_PHASE", 1 }, { "ENABLE_BURNIN_ORBIT", 1 }, { "ENABLE_INTERLACE", 0 }, { "ENABLE_SCANLINE_SS", 0 },
    { "ENABLE_DECAY", 0 }, { "ENABLE_PREBLUR", 1 }, { "ENABLE_GEOMETRY", 0 }, { "SCANLINE_REFERENCE_HEIGHT", 0 },
    // the passes after the pattern (kCrtPost): drawn by the presenter after it (1.0.49)
    { "ENABLE_SHARPEN", 1 }, { "ENABLE_SCANLINE_SOFTEN", 1 }, { "ENABLE_GRAIN", 1 }, { "ENABLE_NOISE_FLOOR", 0 },
    { "ENABLE_GAMUT_EXPAND", 0 },
};
static int DefIndex(const char *name) { for (int i = 0; i < (int)(sizeof(kDefs) / sizeof(kDefs[0])); i++) if (!strcmp(kDefs[i].name, name)) return i; return -1; }
static const int kDefN = (int)(sizeof(kDefs) / sizeof(kDefs[0]));

// Game's thread -> presenter
static std::mutex lk;
static float params[kCrtSlots * 4] = {};        // one float4 per uniform (kCrtParams), then the frame size
static std::string defines;                     // "#define NAME value\n" for each switch, the last read
static std::atomic<int> state{0};               // 0 off, 1 the shader isn't handing off, 2 handing off, -1 not supported
// The presenter's own copies of this frame's halation, glow and wide glow (ReShade's textures) and of the finished
// frame before ReShade's window is drawn on it (kBase), made on ReShade's command list at reshade_finish_effects.
// (t1 kept ReShade's texture pointers until the game's Present and copied from them there: switching ReShade's
// performance mode rebuilt the effects in between, and the copy read freed textures -- a crash in the driver.)
static const int kBase = 3, kTexN = 4;
static ID3D12Resource *cur[kTexN] = {};
static bool curHas[kTexN] = {};                 // found this frame (a texture compiled out: none)
static bool curOk = false;                      // copied since the last Present
static std::atomic<UINT> slotGen{0};            // counts the slot textures being made (the presenter rewrites its views)

// Per staging slot (next to g_stage[s])
static ID3D12Resource *slotTex[kTexN][kStage] = {};
static bool slotOk[kStage] = {};

// The presenter's CRT build of its main shader
static std::mutex blobLk;
// compiled for blobDefs: [0] the main shader (PSMain), [1] the pattern pass (PSCrtPattern, with passes after it),
// [2 + k] kCrtPost[k] (null: its switch off)
// (kBlobN = 2 + kCrtPostN: declared with the presenter's forward declarations)
static ID3DBlob *blobs[kBlobN] = {};
static std::string blobDefs, wantDefs;
static std::atomic<UINT> blobGen{0};
static std::atomic<bool> compiling{false};

// effect_runtime and device calls that return a handle return it through a hidden pointer after `this` in MSVC
// (ReShade's build); MinGW expects it in a register. Called through the vtable with the pointer, as ReShade expects. The
// vtable slot is taken from the member pointer (Itanium ABI: 1 + the byte offset in the vtable), so it can't be miscounted.
template <class PMF> static size_t Slot(PMF pmf)
{
    uintptr_t raw[2] = {};
    memcpy(raw, &pmf, sizeof(raw) < sizeof(pmf) ? sizeof(raw) : sizeof(pmf));
    return (raw[0] - 1) / sizeof(void *);
}
static effect_uniform_variable FindUniform(effect_runtime *rt, const char *effect, const char *name)
{
    typedef effect_uniform_variable *(*Fn)(const effect_runtime *, effect_uniform_variable *, const char *, const char *);
    static const size_t k = Slot(&effect_runtime::find_uniform_variable);
    effect_uniform_variable v = { 0 };
    reinterpret_cast<Fn>((*reinterpret_cast<void ***>(rt))[k])(rt, &v, effect, name);
    return v;
}
static effect_texture_variable FindTexture(effect_runtime *rt, const char *effect, const char *name)
{
    typedef effect_texture_variable *(*Fn)(const effect_runtime *, effect_texture_variable *, const char *, const char *);
    static const size_t k = Slot(&effect_runtime::find_texture_variable);
    effect_texture_variable v = { 0 };
    reinterpret_cast<Fn>((*reinterpret_cast<void ***>(rt))[k])(rt, &v, effect, name);
    return v;
}
static resource ResourceFromView(device *dev, resource_view view)
{
    typedef resource *(*Fn)(const device *, resource *, resource_view);
    static const size_t k = Slot(&device::get_resource_from_view);
    resource r = { 0 };
    reinterpret_cast<Fn>((*reinterpret_cast<void ***>(dev))[k])(dev, &r, view);
    return r;
}

static int DefValue(effect_runtime *rt, const Def &d)
{
    char v[64] = ""; size_t n = sizeof(v);
    if (rt->get_preprocessor_definition_for_effect(kEffect, d.name, v, &n) && v[0]) return atoi(v);
    n = sizeof(v); v[0] = 0;
    if (rt->get_preprocessor_definition(d.name, v, &n) && v[0]) return atoi(v);
    return d.def;
}

static bool Wanted()
{
#ifndef _WIN64
    return false;
#else
    return g_shared.crtHandoff && g_active.load() && !g_dx11.load();
#endif
}

static void StartCompile();

// ReShade's performance mode compiles the settings into the effect as constants: CRT-Standalone then has no uniform
// variables to read (t3: every setting read as 0 -- a black picture). They are taken from the preset, as ReShade
// compiles them in, and where the preset has none, from the shader's initial values (kCrtParams[].def).
static std::map<std::string, std::vector<float>> presetVals;
static std::string presetPath;
static FILETIME presetTime = {};
static double presetChecked = -1.0;
static void ReadPreset(effect_runtime *rt)
{
    const double t = Now();
    if (presetChecked >= 0.0 && t - presetChecked < 3.0) return;   // t17: was 0.5 s (Hellraiser: Revival has a late frame every 0.5 s, on its own clock)
    presetChecked = t;
    char path[1024] = ""; size_t n = sizeof(path);
    rt->get_current_preset_path(path, &n);
    WIN32_FILE_ATTRIBUTE_DATA fa = {};
    if (!path[0] || !GetFileAttributesExA(path, GetFileExInfoStandard, &fa)) { presetVals.clear(); presetPath.clear(); return; }
    if (presetPath == path && CompareFileTime(&fa.ftLastWriteTime, &presetTime) == 0) return;
    presetPath = path; presetTime = fa.ftLastWriteTime;
    presetVals.clear();
    FILE *f = fopen(path, "rb");
    if (!f) return;
    char line[4096];
    bool in = false;
    while (fgets(line, sizeof(line), f))
    {
        char *e = line + strlen(line);
        while (e > line && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
        char *b = line;
        while (*b == ' ' || *b == '\t') b++;
        if (*b == '[') { in = _stricmp(b, "[CRT-Standalone.fx]") == 0; continue; }
        if (!in) continue;
        char *eq = strchr(b, '=');
        if (!eq) continue;
        *eq = 0;
        std::string key(b);
        while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.pop_back();
        std::vector<float> v;
        for (char *c = eq + 1; *c;)
        {
            while (*c == ' ' || *c == ',') c++;
            if (!*c) break;
            if (!_strnicmp(c, "true", 4)) { v.push_back(1.0f); c += 4; continue; }
            if (!_strnicmp(c, "false", 5)) { v.push_back(0.0f); c += 5; continue; }
            char *end = nullptr;
            const float x = strtof(c, &end);
            if (end == c) break;
            v.push_back(x); c = end;
        }
        if (!v.empty()) presetVals[key] = v;
    }
    fclose(f);
}

static void WaitGame() { if (g_gameFence && g_gameFenceVal) WaitFence(g_gameFence, g_gameFenceVal, g_gameFenceEvent); }

// A copy of r in cur[k] (made or remade to its size and format), on ReShade's list; r is in state rs and left in it.
static bool CopyCur(ID3D12GraphicsCommandList *nl, int k, ID3D12Resource *r, D3D12_RESOURCE_STATES rs)
{
    const D3D12_RESOURCE_DESC d = r->GetDesc();
    if (d.SampleDesc.Count > 1 || d.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D) return false;
    if (cur[k])
    {
        const D3D12_RESOURCE_DESC h = cur[k]->GetDesc();
        if (h.Width != d.Width || h.Height != d.Height || h.Format != d.Format) { WaitGame(); SafeRelease(cur[k]); }
    }
    if (!cur[k])
    {
        D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC rd = d;
        rd.Flags = D3D12_RESOURCE_FLAG_NONE; rd.MipLevels = 1; rd.DepthOrArraySize = 1;
        if (FAILED(g_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&cur[k]))))
        { cur[k] = nullptr; return false; }
        cur[k]->SetName(L"BFI CRT-Standalone hand-off (this frame)");
    }
    D3D12_RESOURCE_BARRIER b[2] = { Transition(r, rs, D3D12_RESOURCE_STATE_COPY_SOURCE),
                                    Transition(cur[k], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST) };
    nl->ResourceBarrier(2, b);
    if (d.MipLevels > 1)
    {
        D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {};
        dst.pResource = cur[k]; dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dst.SubresourceIndex = 0;
        src.pResource = r;      src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; src.SubresourceIndex = 0;
        nl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    }
    else nl->CopyResource(cur[k], r);
    b[0] = Transition(r, D3D12_RESOURCE_STATE_COPY_SOURCE, rs);
    b[1] = Transition(cur[k], D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
    nl->ResourceBarrier(2, b);
    return true;
}

// 1.0.58: the PIPELINE CRT-Standalone draws this game's frames with -- 2 HDR10, 1 scRGB, 0 SDR -- by the colour space the
// game set (or a float frame: scRGB)
static std::atomic<int> pipeNow{0};                      // the shader's PIPELINE, as last read
static int PipeForFrames()
{
    const int cs = g_cs12.load();
    if (cs == (int)DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020) return 2;
    if (cs == (int)DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709 || StageFormat() == DXGI_FORMAT_R16G16B16A16_FLOAT) return 1;
    return 0;
}
// reshade_finish_effects (the game's thread): the shader's state for this frame.
static void on_finish(effect_runtime *rt, command_list *cmd, resource_view, resource_view)
{
    if (!Wanted() || !rt) { if (!Wanted()) state = 0; return; }
    if (reinterpret_cast<void *>(rt->get_native()) != (void *)g_sc) return;
    // CRT-Standalone on at all?
    bool on = false;
    rt->enumerate_techniques(kEffect, [&](effect_runtime *r, effect_technique t) { if (r->get_technique_state(t)) on = true; });
    int vals[kDefN];
    for (int i = 0; i < kDefN; i++) vals[i] = DefValue(rt, kDefs[i]);
    static int lastState = -9;
    int st = (!on || vals[0] != 1) ? 1 : 2;
    // 1.0.58: PIPELINE 1/2 for HDR games -- the shader's PIPELINE must be the one for this game's frames
    const int wantPipe = PipeForFrames();
    if (st == 2 && vals[11] != 0) st = -1;                       // ENABLE_SCANLINE_SS: not yet
    else if (st == 2 && vals[1] != wantPipe && vals[1] != 0) st = -3;   // 1.0.62: 0 too (its SDR code on the HDR frame, as the shader draws it)
    pipeNow = vals[1];
    if (st != lastState)
    {
        lastState = st;
        if (st == 2) LOGI("BFI Presenter: CRT-Standalone hands its mask and scanlines to the presenter -- drawn after frame warp%s",
                          wantPipe == 0 ? "" : vals[1] == wantPipe ? (wantPipe == 2 ? " (HDR10, PIPELINE 2)" : " (scRGB, PIPELINE 1)")
                          : wantPipe == 2 ? " (HDR10 frames, PIPELINE 0: PIPELINE 2 is more accurate, at some GPU time)"
                                          : " (scRGB frames, PIPELINE 0: PIPELINE 1 is more accurate, at some GPU time)");
        else if (st == 1) LOGI("BFI Presenter: CRT hand-off on, but CRT-Standalone %s", on ? "doesn't hand off (BFI_PRESENTER_HANDOFF=1 in its preprocessor definitions)" : "isn't on");
        else if (st == -3) LOGW("BFI Presenter: CRT hand-off: CRT-Standalone's PIPELINE is %d, but this game's frames are %s (PIPELINE %d) -- "
                                "the pattern isn't drawn by the presenter; set PIPELINE to %d", vals[1],
                                wantPipe == 2 ? "HDR10" : wantPipe == 1 ? "scRGB" : "SDR", wantPipe, wantPipe);
        else LOGW("BFI Presenter: CRT hand-off: not with CRT-Standalone's ENABLE_SCANLINE_SS=1 yet -- the shader's own pass is needed");
    }
    state = st;
    if (st != 2) { curOk = false; return; }

    float p[kCrtSlots * 4] = {};
    bool presetRead = false;
    int constants = 0;
    for (int i = 0; i < kCrtParamN; i++)
    {
        float *o = &p[i * 4];
        const char *name = kCrtParams[i].name;
        if (!strcmp(name, "CRT_TIMER") || !strcmp(name, "crt_timer")) { o[0] = (float)(fmod(Now(), 86400.0) * 1000.0); continue; }
        if (!strcmp(name, "FRAMECOUNT")) { static uint32_t fc = 0; o[0] = (float)(fc++ & 0xFFFFFF); continue; }
        effect_uniform_variable v = FindUniform(rt, kEffect, name);
        if (!v.handle)
        {
            // compiled in as a constant (performance mode), or out (its switch off: its code is too)
            if (!presetRead) { ReadPreset(rt); presetRead = true; }
            auto it = presetVals.find(name);
            for (int j = 0; j < 4; j++)
                o[j] = (it != presetVals.end() && j < (int)it->second.size()) ? it->second[j] : kCrtParams[i].def[j];
            constants++;
            continue;
        }
        switch (kCrtParams[i].type)
        {
        case 'f': rt->get_uniform_value_float(v, o, 1); break;
        case '2': rt->get_uniform_value_float(v, o, 2); break;
        case '3': rt->get_uniform_value_float(v, o, 3); break;
        case '4': rt->get_uniform_value_float(v, o, 4); break;
        case 'i': { int32_t x = 0; rt->get_uniform_value_int(v, &x, 1); o[0] = (float)x; break; }
        case 'u': { uint32_t x = 0; rt->get_uniform_value_uint(v, &x, 1); o[0] = (float)x; break; }
        case 'b': { bool x = false; rt->get_uniform_value_bool(v, &x, 1); o[0] = x ? 1.0f : 0.0f; break; }
        }
    }
    // The halation and glow textures: ReShade's own, rendered this frame.
    // (halation or glow compiled out: no texture, and its code is out of the presenter's build too -- nothing bound)
    device *dev = rt->get_device();
    ID3D12GraphicsCommandList *nl = cmd ? reinterpret_cast<ID3D12GraphicsCommandList *>(cmd->get_native()) : nullptr;
    bool ok = dev != nullptr && nl != nullptr && g_device != nullptr;
    bool has[kTexN] = {};
    gt::Mark(nl, gt::Q_FIN0);
    struct FinMark { ID3D12GraphicsCommandList *l; ~FinMark() { gt::Mark(l, gt::Q_FIN1); } } finMark{ nl };
    const D3D12_RESOURCE_STATES rs = (D3D12_RESOURCE_STATES)g_shared.crtTexState;   // ReShade's effect textures between passes
    for (int k = 0; ok && k < 3; k++)
    {
        effect_texture_variable tv = FindTexture(rt, kEffect, kTexName[k]);
        resource_view srv = { 0 }, srgb = { 0 };
        if (tv.handle) rt->get_texture_binding(tv, &srv, &srgb);
        const resource r = srv.handle ? ResourceFromView(dev, srv) : resource{ 0 };
        if (!r.handle) continue;
        has[k] = CopyCur(nl, k, reinterpret_cast<ID3D12Resource *>(r.handle), rs);
        if (!has[k]) ok = false;
    }
    // the finished frame as it is now: ReShade's window and overlay are drawn on it after this (shown without the CRT pattern)
    // (only while ReShade's window is open, 1.0.49-t10: two full-frame copies a frame otherwise)
    if (ok && pfx::OverlayOpen())
    {
        const resource bbr = pfx::BackBuffer(rt, rt->get_current_back_buffer_index());
        ok = bbr.handle && CopyCur(nl, kBase, reinterpret_cast<ID3D12Resource *>(bbr.handle), D3D12_RESOURCE_STATE_RENDER_TARGET);
        has[kBase] = ok;
    }
    {
        static bool constLogged = false;
        if (constants > kCrtParamN / 2 && !constLogged)
        {
            constLogged = true;
            LOGI("BFI Presenter: CRT hand-off: CRT-Standalone's settings are compiled in (ReShade's performance mode) -- taken from the preset %s",
                 presetPath.empty() ? "(none: the shader's initial values)" : presetPath.c_str());
        }
    }
    std::string d;
    char line[96];
    for (int i = 0; i < kDefN; i++) { snprintf(line, sizeof(line), "#define %s %d\n", kDefs[i].name, vals[i]); d += line; }
    {
        int post = 0;
        (void)post;
        // always: the pattern is drawn into a texture (with the frame, dx/bfi_crt.h Bake), the main shader reads it
        snprintf(line, sizeof(line), "#define CRT_POST %d\n", 1); d += line;
    }
    {
        std::lock_guard<std::mutex> l(lk);
        memcpy(params, p, sizeof(params) - 8 * sizeof(float));   // the frame size slot is the presenter's
        defines = d;
    }
    curOk = ok;
    for (int k = 0; k < kTexN; k++) curHas[k] = ok && has[k];
    static bool texLogged = false;
    if (!texLogged && ok && (!has[0] || !has[1]))
    {
        texLogged = true;
        LOGI("BFI Presenter: CRT hand-off: CRT-Standalone's textures: halation %s, glow %s, wide glow %s", has[0] ? "found" : "none",
             has[1] ? "found" : "none", has[2] ? "found" : "none");
    }
    {
        std::lock_guard<std::mutex> l(blobLk);
        if (d != blobDefs && d != wantDefs) { wantDefs = d; }
    }
    StartCompile();
}

// The game's Present, on the frame copy list: this frame's halation and glow textures into the slot.
// 1.0.72: slot textures the presenter may be reading are not released on the game's thread straight away. The
// presenter checks a slot (SlotReady) and reads its textures (SlotTex) while recording, outside any lock the game's
// thread takes, so a release there could land between the two: the presenter then recorded a barrier and a view on a
// freed texture (Hellraiser: an access violation in the driver on the presenter's thread, at the same moment as "the
// copies made for ReShade's window freed"). Retired here: the pointer cleared at once (later reads get none), the
// texture released only once the presenter has begun a recording after the one in progress at the time, and the GPU has
// finished all the presenter and the game had submitted by then.
static std::atomic<uint64_t> presStep{0};                // the presenter's recordings begun (NoteStep, on its thread)
static void NoteStep() { presStep.fetch_add(1); }
struct Retired { ID3D12Resource *r; uint64_t step; UINT64 game; UINT64 pres; };
static std::vector<Retired> retiredTex;                 // the game's thread only
static void Retire(ID3D12Resource *&r)
{
    if (!r) return;
    retiredTex.push_back({ r, presStep.load(), g_gameFenceVal, 0 });
    r = nullptr;
}
static void ReleaseRetired()
{
    for (size_t i = 0; i < retiredTex.size();)
    {
        Retired &e = retiredTex[i];
        if (!e.pres && presStep.load() >= e.step + 2) e.pres = g_presFenceVal ? g_presFenceVal : 1;
        const bool gameDone = !g_gameFence || !e.game || g_gameFence->GetCompletedValue() >= e.game;
        const bool presDone = e.pres && (!g_presFence || g_presFence->GetCompletedValue() >= e.pres);
        if (gameDone && presDone) { e.r->Release(); retiredTex.erase(retiredTex.begin() + i); }
        else i++;
    }
}
static void CountBytes();
static void ReleaseIdle();
static void CopyAtPresent(ID3D12GraphicsCommandList *list, UINT s)
{
    // The copies of the frame before ReShade's window (one per slot, 33 MB each at 4K) are needed only while the window
    // is open: released 5 s after it closes (1.0.49-t14: Returnal went over its video memory budget, and with part of it
    // moved to system memory every copy and pass on the GPU took ten times as long).
    {
        static double closedT = -1.0;
        if (pfx::OverlayOpen()) closedT = -1.0;
        else if (closedT < 0.0) closedT = Now();
        else if (Now() - closedT > 5.0)
        {
            bool any = cur[kBase] != nullptr;
            for (UINT k = 0; k < kStage && !any; k++) if (slotTex[kBase][k]) any = true;
            if (any)
            {
                curHas[kBase] = false;
                for (UINT k = 0; k < kStage; k++) Retire(slotTex[kBase][k]);
                slotGen++;
                WaitGame();                                       // ReShade's list read cur[kBase] on the game's queue only
                SafeRelease(cur[kBase]);
                LOGI("BFI Presenter: CRT hand-off: the copies made for ReShade's window freed (closed for 5 s)");
            }
        }
    }
    ReleaseIdle();
    ReleaseRetired();
    bool ok = false;
    if (state.load() == 2 && curOk && Wanted())
    {
        ok = true;
        for (int k = 0; k < kTexN && ok; k++)
        {
            if (!curHas[k])
            {
                if (k != kBase && slotTex[k][s]) { Retire(slotTex[k][s]); slotGen++; }   // compiled out
                continue;                                                                    // the frame before ReShade's window: kept (not read while it is closed)
            }
            const D3D12_RESOURCE_DESC d = cur[k]->GetDesc();
            if (slotTex[k][s])
            {
                const D3D12_RESOURCE_DESC h = slotTex[k][s]->GetDesc();
                if (h.Width != d.Width || h.Height != d.Height || h.Format != d.Format) ok = false;   // resized: until the slots are remade
            }
            else
            {
                D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
                if (FAILED(g_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&slotTex[k][s]))))
                { slotTex[k][s] = nullptr; ok = false; }
                else { slotTex[k][s]->SetName(L"BFI CRT-Standalone hand-off (slot)"); slotGen++; }
            }
        }
        if (ok)
            for (int k = 0; k < kTexN; k++)
            {
                if (!curHas[k]) continue;
                D3D12_RESOURCE_BARRIER b[2] = { Transition(cur[k], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE),
                                                Transition(slotTex[k][s], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST) };
                list->ResourceBarrier(2, b);
                list->CopyResource(slotTex[k][s], cur[k]);
                b[0] = Transition(cur[k], D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
                b[1] = Transition(slotTex[k][s], D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
                list->ResourceBarrier(2, b);
            }
    }
    slotOk[s] = ok;
    curOk = false;
    CountBytes();
}

// The presenter: the texture bound for slot s, view k (null: compiled out of the shader).
static ID3D12Resource *SlotTex(UINT s, int k) { return s < kStage ? slotTex[k][s] : nullptr; }
static bool SlotReady(UINT s) { return s < kStage && slotOk[s]; }

static void ReleaseCur()
{
    curOk = false;
    bool any = false;
    for (int k = 0; k < kTexN; k++) { curHas[k] = false; if (cur[k]) any = true; }
    if (any) WaitGame();
    for (int k = 0; k < kTexN; k++) SafeRelease(cur[k]);
}

static void BakeRelease();
static void ReleaseSlots()
{
    BakeRelease();
    for (int k = 0; k < kTexN; k++) for (UINT s = 0; s < kStage; s++) SafeRelease(slotTex[k][s]);
    for (auto &e : retiredTex) e.r->Release();         // the presenter is stopped here
    retiredTex.clear();
    for (UINT s = 0; s < kStage; s++) slotOk[s] = false;
    slotGen++;
}

// The presenter's main shader with the CRT code in: kShader, the switches defined in front, and at its marker the CRT
// stage (dx/bfi_crt_gen.h) with the samplers it calls. Compiled on a thread of its own (a few seconds at the highest
// optimisation level); the plain shader is drawn until it is ready.
static const char kCrtGlue[] =
    "#define CrtPixelSize (1.0 / float2(BUFFER_WIDTH, BUFFER_HEIGHT))\n"
    "Texture2D<float4> crtHalo : register(t7);\n"
    "Texture2D<float4> crtGlow : register(t8);\n"
    "Texture2D<float4> crtGlowWide : register(t9);\n"
    "Texture2D<float4> crtBase : register(t10);\n"
    // PIPELINE 1/2 (1.0.58): the HDR frame (after the shader's SoopAfter) taken back into its sandwich wherever the pattern reads it
    "float3 CrtSoopIn(float3 c);\n"
    "float4 CrtBB(float2 uv) { const float4 v = src.SampleLevel(linClamp, uv, 0); return float4(CrtSoopIn(v.rgb), v.a); }\n"
    "float4 CrtHalo(float2 uv) { return crtHalo.SampleLevel(linClamp, uv, 0); }\n"
    "float4 CrtGlow(float2 uv) { return crtGlow.SampleLevel(linClamp, uv, 0); }\n"
    "float4 CrtGlowWide(float2 uv) { return crtGlowWide.SampleLevel(linClamp, uv, 0); }\n"
    "#if CRT_POST\n"
    "Texture2D<float4> crtPrev : register(t11);\n"       // the passes after the pattern: the pass before
    "Texture2D<float4> crtGrainRaw : register(t12);\n"   // and the grain pass's own texture
    // PSCrtTail: each folded pass reads its own pixel of the one before from crtFused, not from a texture
    "static float4 crtFused = 0.0;\n"
    "static bool crtFusing = false;\n"
    "float4 CrtPrev(float2 uv) { if (crtFusing) return crtFused; return crtPrev.SampleLevel(linClamp, uv, 0); }\n"
    "float4 CrtGrainRaw(float2 uv) { return crtGrainRaw.SampleLevel(linClamp, uv, 0); }\n"
    "#endif\n";
static const char kCrtApply[] =
    "// what was drawn after the effects (ReShade's window, an overlay) is shown as it is, without the pattern\n"
    "bool CrtOverlay(float2 cp)\n"
    "{\n"
    "    if (!CRT_OVERLAY_CHECK) return false;\n"
    "    const int2 q = int2(cp);\n"
    "    return any(abs(src.Load(int3(q, 0)).rgb - crtBase.Load(int3(q, 0)).rgb) > 0.0005);\n"
    "}\n"
    "// the mask and scanlines at the screen's pixel; the picture, halation and glow from where it came from (moved)\n"
    "float3 CrtApply(float3 c, float2 cp) { return CrtOverlay(cp) ? c : CrtPattern(CrtSoopIn(c), cp, gSrcPos * CrtPixelSize); }\n"
    "#if CRT_POST\n"
    "// with passes after the pattern: the pattern drawn first, at the game frame's pixels, then those passes\n"
    "float4 PSCrtPattern(float4 pos : SV_Position) : SV_Target\n"
    "{\n"
    "    const float3 c = Fetch(pos.xy / srcPerOut);\n"
    "    if (CrtOverlay(pos.xy)) return float4(c, 1.0);\n"
    "    float3 o = CrtPattern(CrtSoopIn(c), pos.xy, gSrcPos * CrtPixelSize);\n"
    "    if (CRT_PATTERN_LAST) o = CrtSoopOut(o);\n"   // 1.0.62: nothing after the pattern -- back into HDR here, no tail pass
    "    return float4(o, 1.0);\n"
    "}\n"
    // Grain's second half, the noise floor, gamut and the corners in one pass (1.0.50): all but grain read only their
    // own pixel of the pass before, so each takes the one before's result as it is -- three full-screen passes fewer
    "float4 PSCrtTail(float4 pos : SV_Position) : SV_Target\n"
    "{\n"
    "    const float2 uv = pos.xy * CrtPixelSize;\n"
    "    float4 o;\n"
    "#if ENABLE_GRAIN\n"
    "    crt_grain_diffuse_PS(pos, uv, o);\n"
    "#else\n"
    "    o = CrtPrev(uv);\n"
    "#endif\n"
    "    crtFusing = true;\n"
    "#if ENABLE_NOISE_FLOOR\n"
    "    crtFused = o; crt_noise_floor_PS(pos, uv, o);\n"
    "#endif\n"
    "    o.rgb = CrtSoopOut(o.rgb);\n"   // PIPELINE 1/2 (1.0.58): SoopAfter, where the shader does it (before gamut and the corners)
    "#if ENABLE_GAMUT_EXPAND\n"
    "    crtFused = o; crt_gamut_expand_PS(pos, uv, o);\n"
    "#endif\n"
    "#if ENABLE_CORNER_ROUND\n"
    "    crtFused = o; crt_corner_round_PS(pos, uv, o);\n"
    "#endif\n"
    "    return o;\n"
    "}\n"
    "float3 CrtColour(float2 pos)\n"
    "{\n"
    "    const float2 cp = pos * srcPerOut;\n"
    "#ifndef CRT_LIGHT\n"       // 1.0.79 t17: see CrtEntry
    "    if (CrtOverlay(cp)) return Fetch(pos);\n"
    "#endif\n"
    "    return crtPrev.SampleLevel(linClamp, cp * CrtPixelSize, 0).rgb;   // the last pass's picture\n"
    "}\n"
    "#else\n"
    "float3 CrtColour(float2 pos) { const float3 c = Fetch(pos); return CrtApply(c, pos * srcPerOut); }\n"
    "#endif\n";

// The textures between the pattern and the passes after it: 10-bit like the frame where the frame is 8- or 10-bit (as
// ReShade's own back buffer: half the memory traffic of 16-bit float), else 16-bit float (1.0.49-t10)
static DXGI_FORMAT PassFormat()
{
    switch (StageFormat())
    {
    case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        return DXGI_FORMAT_R10G10B10A2_UNORM;
    default: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    }
}

// The compiled shaders kept on disk (1.0.50): BFIPresenter_crt.bin next to the ini, the last four builds, each keyed
// to its exact source (CRT-Standalone's switches are compiled in; its sliders are not, so they never cost a build).
// "BFICRT02", a count, then per build its key (8 bytes) and kBlobN blobs, each a 4-byte size (0 = not built) and its bytes.
static const int kCacheN = 4;
// Entry point of build e. The last (1.0.79 t17) is the main shader again with CRT_LIGHT: it only takes the passes' finished
// picture, without the frame warp code the full one carries for ReShade's open window and the split comparison (15,000
// instructions for a copy: 1.6 ms of each flash at 4K, Hellraiser: Revival and Oblivion on an RTX 5080).
static const char *CrtEntry(int e) { return e == 0 || e == kCrtLight ? "PSMain" : e == 1 ? "PSCrtPattern" : kCrtPost[e - 2].entry; }
static void CachePath(char *out, size_t n)
{
    snprintf(out, n, "%s", g_iniPath);
    if (char *e = strrchr(out, '\\')) e[1] = '\0'; else out[0] = '\0';
    strncat(out, "BFIPresenter_crt.bin", n - strlen(out) - 1);
}
static uint64_t CacheKey(const std::string &full)
{
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](const void *p, size_t n) { const uint8_t *b = (const uint8_t *)p; for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; } };
    mix(full.data(), full.size());
    const UINT fl[2] = { D3DCOMPILE_OPTIMIZATION_LEVEL3, D3DCOMPILE_OPTIMIZATION_LEVEL1 };
    mix(fl, sizeof(fl));
    mix("light", 5);
    mix("tail-pipe", 9);   // 1.0.62: builds from before the tail was always made for PIPELINE 1/2 aren't used
    for (int e = 0; e < kBlobN; e++) { const char *en = CrtEntry(e); mix(en, strlen(en)); }
    return h;
}
static bool CacheRead(std::vector<uint8_t> &d)
{
    if (!g_iniPath[0]) return false;
    char path[MAX_PATH]; CachePath(path, sizeof(path));
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz = {};
    bool ok = GetFileSizeEx(f, &sz) && sz.QuadPart >= 12 && sz.QuadPart < 64 * 1024 * 1024;
    DWORD got = 0;
    if (ok) { d.resize((size_t)sz.QuadPart); ok = ReadFile(f, d.data(), (DWORD)d.size(), &got, nullptr) && got == d.size(); }
    CloseHandle(f);
    return ok && memcmp(d.data(), "BFICRT02", 8) == 0;
}
// Each build in the file: where it starts and ends (the key first)
static std::vector<std::pair<size_t, size_t>> CacheBuilds(const std::vector<uint8_t> &d)
{
    std::vector<std::pair<size_t, size_t>> r;
    uint32_t n = 0; memcpy(&n, d.data() + 8, 4);
    size_t at = 12;
    for (uint32_t i = 0; i < n && i < kCacheN; i++)
    {
        const size_t b0 = at;
        if (at + 8 > d.size()) break;
        at += 8;
        bool ok = true;
        for (int e = 0; e < kBlobN && ok; e++)
        {
            uint32_t m = 0;
            if (at + 4 > d.size()) { ok = false; break; }
            memcpy(&m, d.data() + at, 4); at += 4;
            if (at + m > d.size()) ok = false; else at += m;
        }
        if (!ok) break;
        r.push_back({ b0, at });
    }
    return r;
}
static bool CacheLoad(uint64_t key, ID3DBlob *out[kBlobN])
{
    std::vector<uint8_t> d;
    if (!CacheRead(d)) return false;
    HMODULE dc = GetModuleHandleA("d3dcompiler_47.dll");
    typedef HRESULT (WINAPI *PFN_CreateBlob)(SIZE_T, ID3DBlob **);
    PFN_CreateBlob mk = dc ? (PFN_CreateBlob)(void *)GetProcAddress(dc, "D3DCreateBlob") : nullptr;
    if (!mk) return false;
    for (const auto &b : CacheBuilds(d))
    {
        uint64_t k = 0; memcpy(&k, d.data() + b.first, 8);
        if (k != key) continue;
        size_t at = b.first + 8;
        for (int e = 0; e < kBlobN; e++)
        {
            uint32_t m = 0; memcpy(&m, d.data() + at, 4); at += 4;
            out[e] = nullptr;
            if (m && SUCCEEDED(mk(m, &out[e])) && out[e]) memcpy(out[e]->GetBufferPointer(), d.data() + at, m);
            at += m;
        }
        if (out[0]) return true;
        for (int e = 0; e < kBlobN; e++) SafeRelease(out[e]);
        return false;
    }
    return false;
}
static void CacheSave(uint64_t key, ID3DBlob *const got[kBlobN])
{
    if (!g_iniPath[0]) return;
    std::vector<uint8_t> old, d(12);
    const bool had = CacheRead(old);
    memcpy(d.data(), "BFICRT02", 8);
    uint32_t n = 1;
    d.resize(d.size() + 8); memcpy(d.data() + 12, &key, 8);
    for (int e = 0; e < kBlobN; e++)
    {
        const uint32_t m = got[e] ? (uint32_t)got[e]->GetBufferSize() : 0;
        const size_t at = d.size();
        d.resize(at + 4 + m);
        memcpy(d.data() + at, &m, 4);
        if (m) memcpy(d.data() + at + 4, got[e]->GetBufferPointer(), m);
    }
    if (had)
        for (const auto &b : CacheBuilds(old))                // the newest first: up to kCacheN, without this key's old one
        {
            if (n >= kCacheN) break;
            uint64_t k = 0; memcpy(&k, old.data() + b.first, 8);
            if (k == key) continue;
            d.insert(d.end(), old.begin() + (ptrdiff_t)b.first, old.begin() + (ptrdiff_t)b.second);
            n++;
        }
    memcpy(d.data() + 8, &n, 4);
    char path[MAX_PATH], tmp[MAX_PATH + 8];
    CachePath(path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    HANDLE f = CreateFileA(tmp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;                 // a read-only game folder: built each session instead
    DWORD wr = 0;
    const bool ok = WriteFile(f, d.data(), (DWORD)d.size(), &wr, nullptr) && wr == d.size();
    CloseHandle(f);
    if (!ok || !MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING)) DeleteFileA(tmp);
}

static DWORD WINAPI CompileThread(void *)
{
    for (;;)
    {
        std::string defs;
        {
            std::lock_guard<std::mutex> l(blobLk);
            if (wantDefs.empty() || wantDefs == blobDefs) { compiling = false; return 0; }
            defs = wantDefs;
        }
        const double t0 = Now();
        HMODULE dc = LoadLibraryA("d3dcompiler_47.dll");
        PFN_D3DCompile compile = dc ? (PFN_D3DCompile)(void *)GetProcAddress(dc, "D3DCompile") : nullptr;
        std::string srcText(kShader);
        const char *marker = "// @CRT_HANDOFF@";
        const size_t at = srcText.find(marker);
        ID3DBlob *got[kBlobN] = {};
        bool failed = !compile || at == std::string::npos;
        bool cached = false;
        uint64_t key = 0;
        if (!failed)
        {
            std::string full = "#define CRT_HANDOFF 1\n" + defs + srcText.substr(0, at) + kCrtGlue + kCrtHlsl + kCrtApply + srcText.substr(at + strlen(marker));
            key = CacheKey(full);
            cached = CacheLoad(key, got);
        }
        if (!failed && !cached)
        {
            std::string full = "#define CRT_HANDOFF 1\n" + defs + srcText.substr(0, at) + kCrtGlue + kCrtHlsl + kCrtApply + srcText.substr(at + strlen(marker));
            const bool post = defs.find("#define CRT_POST 1") != std::string::npos;
            for (int e = 0; e < kBlobN && !failed; e++)
            {
                const char *entry = CrtEntry(e);
                if (e >= 1 && !post) continue;
                if (e >= 2 && e != kCrtLight)
                {
                    // its switch off (any of them, for one with several: a|b): not drawn
                    bool any = false;
                    std::string sws = kCrtPost[e - 2].sw;
                    for (size_t a = 0; a <= sws.size() && !any; )
                    {
                        size_t b = sws.find('|', a); if (b == std::string::npos) b = sws.size();
                        const std::string sw = "#define " + sws.substr(a, b - a) + " 1\n";
                        if (defs.find(sw) != std::string::npos) any = true;
                        a = b + 1;
                    }
                    // 1.0.62: the tail always with PIPELINE 1/2 -- it does the shader's SoopAfter, back into HDR. With
                    // grain, noise floor, gamut and the corners all switched off it wasn't built, and the picture stayed in
                    // the shader's SDR sandwich, shown as PQ / scRGB (dark shadows, bright highlights).
                    if (!strcmp(entry, "PSCrtTail") && defs.find("#define PIPELINE 0\n") == std::string::npos) any = true;
                    if (!any) continue;
                }
                ID3DBlob *b = nullptr, *err = nullptr;
                const std::string light = e == kCrtLight ? "#define CRT_LIGHT 1\n" + full : std::string();
                const std::string &text = e == kCrtLight ? light : full;
                HRESULT hr = compile(text.data(), text.size(), "bfi_presenter_crt", nullptr, nullptr, entry, "ps_5_0",
                                     e <= 1 || e == kCrtLight ? D3DCOMPILE_OPTIMIZATION_LEVEL3 : D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &b, &err);
                if (FAILED(hr))
                {
                    LOGE("BFI Presenter: CRT hand-off: the shader (%s) failed to compile: %s", entry, err ? (const char *)err->GetBufferPointer() : "?");
                    SafeRelease(b);
                    failed = true;
                }
                SafeRelease(err);
                got[e] = b;
            }
        }
        if (failed) for (int e = 0; e < kBlobN; e++) SafeRelease(got[e]);
        else if (!cached && got[0]) CacheSave(key, got);
        {
            std::lock_guard<std::mutex> l(blobLk);
            for (int e = 0; e < kBlobN; e++) { SafeRelease(blobs[e]); blobs[e] = got[e]; }
            blobDefs = defs;                                        // tried: not again until the switches change
            blobGen++;
        }
        ID3DBlob *b = got[0];
        if (b) LOGI("BFI Presenter: CRT hand-off: shader %s in %.0f ms", cached ? "loaded from BFIPresenter_crt.bin" : "built (kept in BFIPresenter_crt.bin for the next start)", (Now() - t0) * 1000.0);
    }
}
static void StartCompile()
{
    {
        std::lock_guard<std::mutex> l(blobLk);
        if (wantDefs.empty() || wantDefs == blobDefs) return;
    }
    if (compiling.exchange(true)) return;
    HANDLE h = CreateThread(nullptr, 0, CompileThread, nullptr, 0, nullptr);
    if (h) CloseHandle(h); else compiling = false;
}
// The presenter: the compiled shaders (each AddRef'd, null where not built) if newer than `gen`; false: no news.
static bool TakeBlobs(UINT *gen, ID3DBlob *out[kBlobN])
{
    std::lock_guard<std::mutex> l(blobLk);
    if (blobGen.load() == *gen) return false;
    *gen = blobGen.load();
    for (int e = 0; e < kBlobN; e++) { out[e] = blobs[e]; if (out[e]) out[e]->AddRef(); }
    return true;
}
static DWORD WINAPI PsoThread(void *p)
{
    std::shared_ptr<PsoJob> *h = (std::shared_ptr<PsoJob> *)p;
    (*h)->Run();
    delete h;
    return 0;
}
// Takes over the references in cbs; the blob at `first` and later ones are made.
static std::shared_ptr<PsoJob> StartPsos(ID3D12RootSignature *root, ID3DBlob *vs, ID3DBlob *cbs[kBlobN], int first, DXGI_FORMAT mainFmt, DXGI_FORMAT passFmt)
{
    std::shared_ptr<PsoJob> j;
    if (vs && root && cbs[first])
    {
        j = std::make_shared<PsoJob>();
        j->dev = g_device; j->dev->AddRef();
        j->root = root; root->AddRef();
        j->vs = vs; vs->AddRef();
        for (int e = first; e < kBlobN; e++) { j->ps[e] = cbs[e]; cbs[e] = nullptr; j->fmt[e] = e == 0 || e == kCrtLight ? mainFmt : passFmt; }
        std::shared_ptr<PsoJob> *h = new std::shared_ptr<PsoJob>(j);
        HANDLE t = CreateThread(nullptr, 0, PsoThread, h, 0, nullptr);
        if (t) CloseHandle(t); else PsoThread(h);
    }
    for (int e = 0; e < kBlobN; e++) SafeRelease(cbs[e]);
    return j;
}
static bool PostIsGrainRaw(int k) { return !strcmp(kCrtPost[k].entry, "PSCrtGrainRaw"); }
// Pass k of kCrtPost would change the picture with these settings (cp, as ParamsFor gives them): one at its off value
// (the shader's own test: it then leaves the picture as it is) isn't drawn.
static float ParamOf(const float *cp, const char *name)
{
    for (int i = 0; i < kCrtParamN; i++) if (!strcmp(kCrtParams[i].name, name)) return cp[i * 4];
    return 1.0f;                                         // not read: assume on
}
static bool PostOwn(int k, const float *cp)
{
    const char *e = kCrtPost[k].entry;
    if (!strcmp(e, "PSCrtSharpen"))    return ParamOf(cp, "crt_sharpen_strength") >= 0.001f;
    if (!strcmp(e, "PSCrtSoften"))     return ParamOf(cp, "crt_soften_strength") >= 0.001f;
    if (!strcmp(e, "PSCrtGrainRaw") || !strcmp(e, "PSCrtGrain")) return ParamOf(cp, "crt_grain_intensity") > 0.001f;
    if (!strcmp(e, "PSCrtNoiseFloor")) return ParamOf(cp, "crt_noise_floor") > 0.001f;
    if (!strcmp(e, "PSCrtGamut"))      return ParamOf(cp, "crt_gamut_expand_strength") >= 0.001f;
    if (!strcmp(e, "PSCrtCorner"))     return ParamOf(cp, "crt_corner_size") >= 0.001f || ParamOf(cp, "crt_corner_border") >= 0.001f;
    if (!strcmp(e, "PSCrtTail"))       // the folded passes: drawn when any of them changes the picture
        return ParamOf(cp, "crt_grain_intensity") > 0.001f || ParamOf(cp, "crt_noise_floor") > 0.001f ||
               ParamOf(cp, "crt_gamut_expand_strength") >= 0.001f ||
               ParamOf(cp, "crt_corner_size") >= 0.001f || ParamOf(cp, "crt_corner_border") >= 0.001f;
    return true;
}
// 1.0.62: nothing drawn after the pattern (each pass compiled out or at its off value): the pattern pass goes back into
// HDR itself for PIPELINE 1/2 (CRT_PATTERN_LAST) and the tail isn't drawn just for that -- one full-screen pass fewer
static bool PatternLast(const float *cp)
{
    std::lock_guard<std::mutex> l(blobLk);
    for (int k = 0; k < kCrtPostN; k++) if (blobs[2 + k] && PostOwn(k, cp)) return false;
    return true;
}
static bool PostOn(int k, const float *cp)
{
    if (PostOwn(k, cp)) return true;
    // PIPELINE 1/2 (1.0.58): the tail turns the picture back into HDR -- drawn whenever another pass comes after the pattern
    return pipeNow.load() >= 1 && !strcmp(kCrtPost[k].entry, "PSCrtTail") && !PatternLast(cp);
}
// The presenter: this frame's settings, with the frame size (w, h).
static void ParamsFor(float *out, float w, float h)
{
    std::lock_guard<std::mutex> l(lk);
    memcpy(out, params, sizeof(params));
    out[kCrtParamN * 4 + 0] = w;
    out[kCrtParamN * 4 + 1] = h;
    out[kCrtParamN * 4 + 2] = pfx::OverlayOpen() ? 1.0f : 0.0f;   // what is drawn after the effects: only with ReShade's window open
    out[kCrtParamN * 4 + 3] = PatternLast(out) ? 1.0f : 0.0f;     // 1.0.62: CRT_PATTERN_LAST
}

static int StateNow() { return state.load(); }
static UINT SlotGen() { return slotGen.load(); }


// ---- The CRT picture made with the game's frame (1.0.49-t7) ----
// t4-t6 drew the pattern (and from t5 the passes after it) in the presenter, just before the refresh it is shown on:
// heavier refreshes on the strobe's own deadline, and more of them missed (dark flashes). Now, at the game's Present, the
// frame's CRT picture is drawn on the game's queue into bOut[s] with the slot (once per game frame, as CRT-Standalone
// itself does), and the presenter only reads it. Only a flash shown moved (frame warp) draws it in the presenter.
static const UINT kBakeCbStride = (UINT)((kCrtSlots * 16 + 255) & ~255);
static ID3D12RootSignature *bRoot = nullptr;
static ID3D12PipelineState *bPso[1 + kCrtPostN] = {};
static UINT bBlobGen = 0;
static std::shared_ptr<PsoJob> bJob;              // being made by the driver, on its own thread
static DXGI_FORMAT bPsoFmt = DXGI_FORMAT_UNKNOWN;   // what bPso draw into
static ID3D12DescriptorHeap *bHeap = nullptr, *bRtvHeap = nullptr;
static ID3D12Resource *bRt[4] = {};                 // [0] [1] in turn (the game's queue only), [2] [3] grain's in turn
// Grain's first half, kept for the presenter (1.0.50): a flash moved by frame warp takes its frame's grain from here
// instead of making it again (0.68 ms of its 1.2 in Onimusha with grain on). Two in turn, each with the bake it is from
// (tag; 0 while rewritten) and the presenter's fence it was last read at -- the game's queue waits for that before
// drawing into it again. Kept in COMMON between uses (read on the presenter's queue).
static std::atomic<UINT64> bGrainTag[2] = {}, bGrainRead[2] = {}, bSlotTag[kStage] = {};
static UINT64 bTagNext = 0;
static int bRing = 0;
static std::atomic<UINT> bRingGen{0};
static ID3D12Resource *bOut[kStage] = {};           // the slot's CRT picture (COMMON between uses)
static std::atomic<bool> bOk[kStage] = {};   // read by the presenter while the game's Present changes it
static std::atomic<UINT> bOutGen{0};
// 1.0.50: the picture is recorded in its own list, submitted after the frame is published -- so its passes (1.2 ms in
// Onimusha) don't make the frame late; until its fence is done the presenter draws the flash's CRT picture itself
static std::atomic<UINT64> bFence[kStage] = {};
static ID3D12Resource *bCb = nullptr;
static uint8_t *bCbMap = nullptr;
static ID3D12Resource *bSeenSrc[kStage] = {}, *bSeenTex[kStage][kTexN] = {};
static UINT bSrvStride = 0, bRtvStride = 0;
static DXGI_FORMAT bFmt = DXGI_FORMAT_UNKNOWN;     // the format bPso were made for
static bool bFailed = false;
static std::atomic<bool> bSkip{false};              // most flashes are shown moved: not made (SetBakeSkip)
// Video memory (1.0.50): the per-frame CRT picture keeps one full-size texture per slot and three to draw in (about 330 MB
// at 4K). With the game close to its video memory budget it isn't made, and its textures are freed: each refresh then
// draws its CRT picture itself, once per new picture (as 1.0.49-t6), which costs GPU time on the strobe's deadline instead.
static std::atomic<bool> bTight{false};
static bool bFreed = true;
static void SetMemoryTight(bool tight)
{
    if (bTight.exchange(tight) != tight)
        LOGI("BFI Presenter: CRT hand-off: %s", tight ? "the game is close to its video memory budget -- the CRT picture is no longer made with each frame (its textures freed; with grain on, the grain still is); each refresh draws it"
                                                      : "video memory to spare again -- the CRT picture is made with each frame");
}
static void SetBakeSkip(bool skip)
{
    // 1.0.72: told only while the shader hands off (it was logged with the hand-off off too, where it changes nothing)
    if (bSkip.exchange(skip) != skip && state.load() == 2)
        LOGI("BFI Presenter: CRT hand-off: %s", skip ? "most flashes are moved by frame warp -- each draws its CRT picture, none is made with the frame (with grain on it still is: moved flashes take its grain)"
                                                     : "the CRT picture is made with each frame again (most flashes shown as rendered)");
}
// heap: [s] the slot's frame (t0..t6), [kStage + 4 s ..] its four textures (t7-t10), [5 kStage + 4 g + 2 from] the pairs
// (t11 t12: bRt[from], grain's bRt[2 + g])

static bool BakeSetup()
{
    if (bFailed) return false;
    if (!bRoot)
    {
        D3D12_DESCRIPTOR_RANGE r[10] = {};
        for (int i = 0; i < 10; i++) { r[i].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; r[i].NumDescriptors = 1; r[i].BaseShaderRegister = (UINT)i; }
        r[7].NumDescriptors = 4;                     // t7-t10
        r[8].BaseShaderRegister = 11; r[8].NumDescriptors = 2;   // t11-t12
        D3D12_ROOT_PARAMETER pr[11] = {};
        pr[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        pr[0].Constants.ShaderRegister = 0; pr[0].Constants.Num32BitValues = sizeof(Constants) / 4;
        pr[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        const int map[10] = { 0, 1, 2, 3, 4, 5, 6, 7, -1, 8 };   // params 1-8 and 10: t0..t6, t7-t10, (9 = b1), t11-t12
        for (int i = 1; i <= 10; i++)
        {
            if (i == 9) continue;
            pr[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            pr[i].DescriptorTable.NumDescriptorRanges = 1;
            pr[i].DescriptorTable.pDescriptorRanges = &r[map[i - 1]];
            pr[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        }
        pr[9].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; pr[9].Descriptor.ShaderRegister = 1;
        pr[9].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_STATIC_SAMPLER_DESC samp = {};
        samp.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        samp.AddressU = samp.AddressV = samp.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samp.MaxLOD = D3D12_FLOAT32_MAX; samp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 11; rsd.pParameters = pr; rsd.NumStaticSamplers = 1; rsd.pStaticSamplers = &samp;
        ID3DBlob *rb = nullptr, *re = nullptr;
        bool ok = SUCCEEDED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rb, &re)) &&
                  SUCCEEDED(g_device->CreateRootSignature(0, rb->GetBufferPointer(), rb->GetBufferSize(), IID_PPV_ARGS(&bRoot)));
        SafeRelease(rb); SafeRelease(re);
        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; hd.NumDescriptors = 5 * kStage + 8; hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        ok = ok && SUCCEEDED(g_device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&bHeap)));
        D3D12_DESCRIPTOR_HEAP_DESC rh = {}; rh.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; rh.NumDescriptors = 4 + kStage;   // bRt, then bOut
        ok = ok && SUCCEEDED(g_device->CreateDescriptorHeap(&rh, IID_PPV_ARGS(&bRtvHeap)));
        D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = (UINT64)kBakeCbStride * kStage; bd.Height = 1; bd.DepthOrArraySize = 1;
        bd.MipLevels = 1; bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ok = ok && SUCCEEDED(g_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&bCb)));
        D3D12_RANGE nr = { 0, 0 };
        ok = ok && SUCCEEDED(bCb->Map(0, &nr, (void **)&bCbMap));
        if (!ok)
        {
            bFailed = true;
            LOGE("BFI Presenter: CRT hand-off: the game-side pass could not be set up -- drawn by the presenter");
            return false;
        }
        bSrvStride = g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        bRtvStride = g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    }
    ID3DBlob *cbs[kBlobN] = {};
    if ((bPso[0] || bJob) && bFmt != PassFormat()) bBlobGen = 0;   // the frame's format changed: made again
    if (TakeBlobs(&bBlobGen, cbs))
    {
        bFmt = PassFormat();
        bJob = StartPsos(bRoot, g_shBlob[0], cbs, 1, PassFormat(), PassFormat());
        if (!bJob && bPso[0])                                        // nothing to draw with these switches
        {
            WaitGame();
            for (int k = 0; k <= kCrtPostN; k++) SafeRelease(bPso[k]);
        }
    }
    if (bJob && bJob->done.load(std::memory_order_acquire))
    {
        if (bPso[0]) WaitGame();                                     // the old ones may still be drawing
        for (int k = 0; k <= kCrtPostN; k++) SafeRelease(bPso[k]);
        if (bJob->ok) for (int k = 0; k <= kCrtPostN; k++) std::swap(bPso[k], bJob->out[k + 1]);
        bPsoFmt = bFmt;
        bJob.reset();
    }
    if (bPso[0] && bPsoFmt != PassFormat()) return false;            // the old ones, for another format: not used
    return bPso[0] != nullptr;
}

static void BakeWaitGame() { WaitGame(); }

// The game's Present, on the frame copy list after CopyAtPresent: slot s's CRT picture into bOut[s].
// waitRead: the presenter's fence value it may still be reading slot s at (its bOut[s] is remade only after it).
static bool Bake(ID3D12GraphicsCommandList *list, UINT s, ID3D12Resource *stage, UINT64 waitRead, UINT64 *presWait)
{
    bOk[s] = false;
    bFence[s] = UINT64_MAX;                          // not shown until the submission it is recorded in is done
    if (bTight.load())
    {
        if (!bFreed)
        {
            // no slot's picture offered any more first; then wait until the presenter has drawn all it reserved (it
            // reserves its fence value before it asks for a picture, so a draw that still got one is covered)
            for (UINT j = 0; j < kStage; j++) bOk[j] = false;
            std::atomic_thread_fence(std::memory_order_seq_cst);
            WaitGame();
            const UINT64 drawn = g_presFenceVal;
            if (g_presFence && drawn) WaitFence(g_presFence, drawn, g_gameFenceEvent);
            for (UINT j = 0; j < kStage; j++) SafeRelease(bOut[j]);
            bOutGen++;
            bFreed = true;
        }
        // grain's first half is still made with the frame (four textures of the eleven; 1.0.50-t8): each refresh draws
        // the rest of its CRT picture, with the frame's grain -- without grain nothing is, and they are freed too
        float q[kCrtSlots * 4];
        ParamsFor(q, 1.0f, 1.0f);
        if (!(ParamOf(q, "crt_grain_intensity") > 0.001f))
        {
            bSlotTag[s] = 0;
            if (bRt[0] || bRt[2])
            {
                for (int g = 0; g < 2; g++) bGrainTag[g] = 0;
                for (UINT j = 0; j < kStage; j++) bSlotTag[j] = 0;
                std::atomic_thread_fence(std::memory_order_seq_cst);
                WaitGame();
                if (g_presFence && g_presFenceVal) WaitFence(g_presFence, g_presFenceVal, g_gameFenceEvent);
                for (int k = 0; k < 4; k++) SafeRelease(bRt[k]);
                bRingGen++;
            }
            return false;
        }
    }
    const bool tight = bTight.load();
    bSlotTag[s] = 0;
    // Most flashes moved: not made -- unless grain is on: moved flashes take their frame's grain from it (1.0.50)
    bool skip = bSkip.load();
    if (skip)
    {
        float q[kCrtSlots * 4];
        ParamsFor(q, 1.0f, 1.0f);
        if (ParamOf(q, "crt_grain_intensity") > 0.001f) skip = false;
    }
    if (skip || !(state.load() == 2 && slotOk[s] && Wanted() && stage) || !BakeSetup()) return false;
    if (!tight) bFreed = false;
    const D3D12_RESOURCE_DESC sd = stage->GetDesc();
    const UINT fw = (UINT)sd.Width, fh = sd.Height;
    // the working textures (the game's queue only) and the slot's output
    const DXGI_FORMAT pf = PassFormat();
    if (bRt[0] && (bRt[0]->GetDesc().Width != fw || bRt[0]->GetDesc().Height != fh || bRt[0]->GetDesc().Format != pf))
    {
        WaitGame();
        if (g_presFence && g_presFenceVal) WaitFence(g_presFence, g_presFenceVal, g_gameFenceEvent);   // grain's: the presenter's too
        for (int g = 0; g < 2; g++) bGrainTag[g] = 0;
        for (int k = 0; k < 4; k++) SafeRelease(bRt[k]);
        bRingGen++;
    }
    if (bOut[s] && (bOut[s]->GetDesc().Width != fw || bOut[s]->GetDesc().Height != fh || bOut[s]->GetDesc().Format != pf))
    {
        if (waitRead && g_presFence) WaitFence(g_presFence, waitRead, g_gameFenceEvent);
        SafeRelease(bOut[s]);
    }
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd = {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; rd.Width = fw; rd.Height = fh; rd.DepthOrArraySize = 1;
    rd.MipLevels = 1; rd.Format = pf; rd.SampleDesc.Count = 1;
    bool madeRt = false;
    for (int k = 0; k < 4; k++)
    {
        if (bRt[k]) continue;
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        const D3D12_RESOURCE_STATES st = k < 2 ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COMMON;
        if (FAILED(g_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, st, nullptr, IID_PPV_ARGS(&bRt[k]))))
        { bRt[k] = nullptr; return false; }
        if (k >= 2) bRingGen++;
        bRt[k]->SetName(L"BFI CRT-Standalone hand-off (game side)");
        D3D12_CPU_DESCRIPTOR_HANDLE h = bRtvHeap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += (SIZE_T)k * bRtvStride;
        g_device->CreateRenderTargetView(bRt[k], nullptr, h);
        madeRt = true;
    }
    if (madeRt)
    {
        // (bRt[from], bRt[2 + g]) at 5 kStage + 4 g + 2 from
        for (int g = 0; g < 2; g++)
            for (int from = 0; from < 2; from++)
                for (int v = 0; v < 2; v++)
                {
                    D3D12_CPU_DESCRIPTOR_HANDLE h = bHeap->GetCPUDescriptorHandleForHeapStart();
                    h.ptr += (SIZE_T)(5 * kStage + 4 * g + 2 * from + v) * bSrvStride;
                    g_device->CreateShaderResourceView(bRt[v ? 2 + g : from], nullptr, h);
                }
    }
    if (!bOut[s] && !tight)
    {
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;       // the last pass draws into it (t10: drawn, then copied)
        if (FAILED(g_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&bOut[s]))))
        { bOut[s] = nullptr; return false; }
        bOut[s]->SetName(L"BFI CRT-Standalone hand-off (the slot's CRT picture)");
        D3D12_CPU_DESCRIPTOR_HANDLE h = bRtvHeap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += (SIZE_T)(4 + s) * bRtvStride;
        g_device->CreateRenderTargetView(bOut[s], nullptr, h);
        bOutGen++;
    }
    // the slot's views (its frame, its four textures), rewritten when they change (the slot's last use is done)
    if (bSeenSrc[s] != stage)
    {
        bSeenSrc[s] = stage;
        D3D12_SHADER_RESOURCE_VIEW_DESC pv = {};
        pv.Format = StageFormat(); pv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        pv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; pv.Texture2D.MipLevels = 1;
        D3D12_CPU_DESCRIPTOR_HANDLE h = bHeap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += (SIZE_T)s * bSrvStride;
        g_device->CreateShaderResourceView(stage, &pv, h);
    }
    for (int t = 0; t < kTexN; t++)
    {
        ID3D12Resource *r = slotTex[t][s];
        if (bSeenTex[s][t] == r && r) continue;
        bSeenTex[s][t] = r;
        D3D12_SHADER_RESOURCE_VIEW_DESC cv = {};
        cv.Format = r ? r->GetDesc().Format : DXGI_FORMAT_R16G16B16A16_FLOAT;
        cv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        cv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; cv.Texture2D.MipLevels = 1;
        D3D12_CPU_DESCRIPTOR_HANDLE h = bHeap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += (SIZE_T)(kStage + 4 * s + (UINT)t) * bSrvStride;
        g_device->CreateShaderResourceView(r, &cv, h);
    }
    // this frame's settings
    float cp[kCrtSlots * 4];
    ParamsFor(cp, (float)fw, (float)fh);
    memcpy(bCbMap + (size_t)s * kBakeCbStride, cp, sizeof(cp));
    Constants k = {};
    k.srcPerOutX = 1.0f; k.srcPerOutY = 1.0f;                // the game frame's own pixels, as rendered (not moved)

    ID3D12DescriptorHeap *heaps[] = { bHeap };
    list->SetDescriptorHeaps(1, heaps);
    list->SetGraphicsRootSignature(bRoot);
    list->SetGraphicsRoot32BitConstants(0, sizeof(Constants) / 4, &k, 0);
    D3D12_GPU_DESCRIPTOR_HANDLE g0 = bHeap->GetGPUDescriptorHandleForHeapStart();
    D3D12_GPU_DESCRIPTOR_HANDLE src = g0; src.ptr += (UINT64)s * bSrvStride;
    for (UINT i = 1; i <= 7; i++) list->SetGraphicsRootDescriptorTable(i, src);   // t0 (t1-t6: not read here)
    D3D12_GPU_DESCRIPTOR_HANDLE tx = g0; tx.ptr += (UINT64)(kStage + 4 * s) * bSrvStride;
    list->SetGraphicsRootDescriptorTable(8, tx);
    list->SetGraphicsRootConstantBufferView(9, bCb->GetGPUVirtualAddress() + (UINT64)s * kBakeCbStride);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D12_VIEWPORT vp = { 0.0f, 0.0f, (float)fw, (float)fh, 0.0f, 1.0f };
    D3D12_RECT sc = { 0, 0, (LONG)fw, (LONG)fh };
    list->RSSetViewports(1, &vp);
    list->RSSetScissorRects(1, &sc);

    D3D12_RESOURCE_BARRIER in[1 + kTexN]; UINT nin = 0;
    in[nin++] = Transition(stage, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    for (int t = 0; t < kTexN; t++)
        if (slotTex[t][s]) in[nin++] = Transition(slotTex[t][s], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    list->ResourceBarrier(nin, in);

    int steps[kCrtPostN], ns = 0, lastMain = -1;      // the passes drawn, in order; the last that isn't grain's first half
    bool grain = false;
    for (int p = 0; p < kCrtPostN; p++)
        if (bPso[1 + p] && PostOn(p, cp)) { steps[ns++] = p; if (!PostIsGrainRaw(p)) lastMain = ns - 1; else grain = true; }
    if (tight)
    {
        // up to grain's first half only, nothing into bOut (freed)
        if (!grain) return false;
        int n = 0;
        while (n < ns && !PostIsGrainRaw(steps[n])) n++;
        ns = n + 1;
        lastMain = -2;
    }
    // grain's texture: the one of the two not read by the presenter last (it waits for the read it may still do)
    const int g = bRing;
    if (grain)
    {
        bRing ^= 1;
        bGrainTag[g] = 0;
        std::atomic_thread_fence(std::memory_order_seq_cst);
        const UINT64 r = bGrainRead[g].load();
        if (presWait && r > *presWait) *presWait = r;
    }
    // t: 0 1 = bRt in turn, 2 = grain's (bRt[2 + g]), 3 = bOut[s] (the last pass draws straight into it)
    auto into = [&](int t, ID3D12PipelineState *pp, int from)
    {
        ID3D12Resource *r = t < 2 ? bRt[t] : t == 2 ? bRt[2 + g] : bOut[s];
        const D3D12_RESOURCE_STATES idle = t < 2 ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COMMON;
        const D3D12_RESOURCE_STATES after = t == 2 ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE : idle;   // grain's: read next
        D3D12_RESOURCE_BARRIER b = Transition(r, idle, D3D12_RESOURCE_STATE_RENDER_TARGET);
        list->ResourceBarrier(1, &b);
        D3D12_GPU_DESCRIPTOR_HANDLE ph = g0; ph.ptr += (UINT64)(5 * kStage + 4 * g + 2 * (UINT)(from >= 0 ? from : 1)) * bSrvStride;
        list->SetGraphicsRootDescriptorTable(10, ph);
        D3D12_CPU_DESCRIPTOR_HANDLE rh = bRtvHeap->GetCPUDescriptorHandleForHeapStart();
        rh.ptr += (SIZE_T)(t < 2 ? t : t == 2 ? 2 + g : 4 + (int)s) * bRtvStride;
        list->OMSetRenderTargets(1, &rh, FALSE, nullptr);
        list->SetPipelineState(pp);
        list->DrawInstanced(3, 1, 0, 0);
        b = Transition(r, D3D12_RESOURCE_STATE_RENDER_TARGET, after);
        list->ResourceBarrier(1, &b);
    };
    int last = 0;
    gt::Mark(list, gt::Q_B0);
    into(lastMain == -1 ? 3 : 0, bPso[0], -1);
    gt::Mark(list, gt::Q_B0 + 1);                                    // each pass timed (the timing log): the pattern
    for (int i = 0; i < ns; i++)
    {
        const int p = steps[i];
        if (PostIsGrainRaw(p)) into(2, bPso[1 + p], last);
        else { into(i == lastMain ? 3 : 1 - last, bPso[1 + p], last); last = 1 - last; }
        gt::Mark(list, gt::Q_B0 + 2 + p);                            // and each pass after it
    }
    for (UINT i = 0; i < nin; i++) std::swap(in[i].Transition.StateBefore, in[i].Transition.StateAfter);
    list->ResourceBarrier(nin, in);
    if (grain)
    {
        D3D12_RESOURCE_BARRIER gb = Transition(bRt[2 + g], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
        list->ResourceBarrier(1, &gb);
        const UINT64 tag = ++bTagNext;
        bSlotTag[s] = tag;
        bGrainTag[g] = tag;                              // the presenter takes it once the bake's fence is done
    }
    else bSlotTag[s] = 0;
    bOk[s] = !tight;                                 // shown once its own fence is done (BakeSubmitted, BakeReady)
    static bool logged = false;
    if (!logged && !tight) { logged = true; LOGI("BFI Presenter: CRT hand-off: each frame's CRT picture is drawn with the frame (the game's queue); flashes moved by frame warp draw their own"); }
    return true;
}
// The game side's video memory, once a second (the settings window and the OSD show it)
static void CountBytes()
{
    static double countT = 0.0;
    const double tn = Now();
    if (tn - countT <= 1.0) return;
    countT = tn;
    UINT64 n = 0;
    for (int k = 0; k < kTexN; k++) { n += ResBytes(cur[k]); for (UINT j = 0; j < kStage; j++) n += ResBytes(slotTex[k][j]); }
    for (UINT j = 0; j < kStage; j++) n += ResBytes(bOut[j]);
    for (int k = 0; k < 4; k++) n += ResBytes(bRt[k]);
    g_bytesCrtGame = n;
}
static void ReleaseIdle()
{
    // Not in use (the hand-off off, or CRT-Standalone not handing off) for 5 s: all of its textures freed (1.0.50-t8:
    // Returnal kept 291 MB after CRT-Standalone stopped handing off, while the game was over its budget)
    {
        static double idleT = -1.0;
        if (state.load() == 2 && Wanted()) idleT = -1.0;
        else if (idleT < 0.0) idleT = Now();
        else if (Now() - idleT > 5.0)
        {
            bool any = false;
            for (int k = 0; k < kTexN; k++) { if (cur[k]) any = true; for (UINT j = 0; j < kStage; j++) if (slotTex[k][j]) any = true; }
            for (UINT j = 0; j < kStage; j++) if (bOut[j]) any = true;
            for (int k = 0; k < 4; k++) if (bRt[k]) any = true;
            if (any)
            {
                const double mb = (double)g_bytesCrtGame.load() / 1048576.0;
                for (UINT j = 0; j < kStage; j++) { bOk[j] = false; slotOk[j] = false; bSlotTag[j] = 0; }
                for (int g = 0; g < 2; g++) bGrainTag[g] = 0;
                std::atomic_thread_fence(std::memory_order_seq_cst);
                WaitGame();
                if (g_presFence && g_presFenceVal) WaitFence(g_presFence, g_presFenceVal, g_gameFenceEvent);
                for (int k = 0; k < kTexN; k++) { SafeRelease(cur[k]); curHas[k] = false; for (UINT j = 0; j < kStage; j++) SafeRelease(slotTex[k][j]); }
                curOk = false;
                for (UINT j = 0; j < kStage; j++) { SafeRelease(bOut[j]); bSeenSrc[j] = nullptr; for (int t = 0; t < kTexN; t++) bSeenTex[j][t] = nullptr; }
                for (int k = 0; k < 4; k++) SafeRelease(bRt[k]);
                bFreed = true;
                slotGen++; bOutGen++; bRingGen++;
                g_bytesCrtGame = 0;
                LOGI("BFI Presenter: CRT hand-off not in use -- its textures freed (%.0f MB)", mb);
            }
        }
    }
}
static ID3D12Resource *BakeOut(UINT s) { return s < kStage ? bOut[s] : nullptr; }
static bool BakeReady(UINT s)
{
    return s < kStage && bOk[s] && bOut[s] && g_gameFence && g_gameFence->GetCompletedValue() >= bFence[s].load();
}
static void BakeSubmitted(UINT s, UINT64 fence) { if (s < kStage) bFence[s] = fence; }
// The presenter, for a moved flash of slot s, about to read at its fence value pres: which of grain's two textures holds
// that frame's grain (-1: none -- it makes it itself). Its read is noted before the tag is checked again, so the game's
// queue either sees it (and waits) or has already marked the texture as rewritten (and this returns -1).
static int GrainFor(UINT s, UINT64 pres)
{
    if (s >= kStage || !g_gameFence) return -1;
    const UINT64 tag = bSlotTag[s].load();
    if (!tag || g_gameFence->GetCompletedValue() < bFence[s].load()) return -1;
    for (int g = 0; g < 2; g++)
    {
        if (bGrainTag[g].load() != tag) continue;
        if (pres > bGrainRead[g].load()) bGrainRead[g] = pres;
        std::atomic_thread_fence(std::memory_order_seq_cst);
        return bGrainTag[g].load() == tag && bRt[2 + g] ? g : -1;
    }
    return -1;
}
static ID3D12Resource *GrainTex(int g) { return g >= 0 && g < 2 ? bRt[2 + g] : nullptr; }
static UINT RingGen() { return bRingGen.load(); }
static UINT BakeGen() { return bOutGen.load(); }
static void BakeRelease()
{
    bJob.reset();
    for (int k = 0; k <= kCrtPostN; k++) SafeRelease(bPso[k]);
    for (int g = 0; g < 2; g++) bGrainTag[g] = 0;
    for (UINT j = 0; j < kStage; j++) bSlotTag[j] = 0;
    for (int k = 0; k < 4; k++) SafeRelease(bRt[k]);
    bRingGen++;
    for (UINT s = 0; s < kStage; s++) { SafeRelease(bOut[s]); bOk[s] = false; bSeenSrc[s] = nullptr; for (int t = 0; t < kTexN; t++) bSeenTex[s][t] = nullptr; }
    if (bCb && bCbMap) bCb->Unmap(0, nullptr);
    bCbMap = nullptr;
    SafeRelease(bCb); SafeRelease(bHeap); SafeRelease(bRtvHeap); SafeRelease(bRoot);
    bBlobGen = 0; bFailed = false;
    bOutGen++;
}

static void Release()
{
    ReleaseSlots();
    ReleaseCur();
}
static void on_destroy_rt(effect_runtime *) { ReleaseCur(); }

static void Register(bool on)
{
    if (on)
    {
        reshade::register_event<reshade::addon_event::reshade_finish_effects>(on_finish);
        reshade::register_event<reshade::addon_event::destroy_effect_runtime>(on_destroy_rt);
    }
    else
    {
        reshade::unregister_event<reshade::addon_event::reshade_finish_effects>(on_finish);
        reshade::unregister_event<reshade::addon_event::destroy_effect_runtime>(on_destroy_rt);
    }
}
}   // namespace crt
