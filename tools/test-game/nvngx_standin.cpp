// BFI Test Game -- stand-in for DLSS (nvngx.dll). It is NOT NVIDIA's library and does no upscaling: it has the few functions
// the test game calls, with the names and shapes of the public DLSS SDK headers, so BFI Presenter picks up the test game's
// motion vectors and depth as it does in a game that calls DLSS directly. EvaluateFeature copies Color to Output.
// Copyright (C) 2026 artzox. SPDX-License-Identifier: GPL-3.0-or-later
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d12.h>
#include <map>
#include <mutex>
#include <string>

static const int kOk = 1, kFail = (int)0xBAD00000;
struct Value { int kind = 0; double f = 0; unsigned long long u = 0; void *p = nullptr; };   // kind: 1 number, 2 pointer
struct Params { const void *const *vt; std::map<std::string, Value> v; std::mutex m; };

static void SetNum(Params *s, const char *n, double f, unsigned long long u) { std::lock_guard<std::mutex> l(s->m); Value &x = s->v[n]; x = Value(); x.kind = 1; x.f = f; x.u = u; }
static void SetPtr(Params *s, const char *n, void *p) { std::lock_guard<std::mutex> l(s->m); Value &x = s->v[n]; x = Value(); x.kind = 2; x.p = p; }
static bool Find(const Params *s, const char *n, int kind, Value &o)
{
    std::lock_guard<std::mutex> l(const_cast<Params *>(s)->m);
    auto i = s->v.find(n);
    if (i == s->v.end() || i->second.kind != kind) return false;
    o = i->second; return true;
}
static void SetVoid(Params *s, const char *n, void *p) { SetPtr(s, n, p); }
static void SetInt(Params *s, const char *n, int v) { SetNum(s, n, v, (unsigned long long)(long long)v); }
static void SetUint(Params *s, const char *n, unsigned v) { SetNum(s, n, v, v); }
static void SetDouble(Params *s, const char *n, double v) { SetNum(s, n, v, (unsigned long long)(long long)v); }
static void SetFloat(Params *s, const char *n, float v) { SetNum(s, n, v, (unsigned long long)(long long)v); }
static void SetUll(Params *s, const char *n, unsigned long long v) { SetNum(s, n, (double)v, v); }
static int GetVoid(const Params *s, const char *n, void **o) { Value x; if (!Find(s, n, 2, x)) return kFail; *o = x.p; return kOk; }
static int GetNone(const Params *, const char *, void **) { return kFail; }                     // D3D11 resources: never
static int GetInt(const Params *s, const char *n, int *o) { Value x; if (!Find(s, n, 1, x)) return kFail; *o = (int)x.u; return kOk; }
static int GetUint(const Params *s, const char *n, unsigned *o) { Value x; if (!Find(s, n, 1, x)) return kFail; *o = (unsigned)x.u; return kOk; }
static int GetDouble(const Params *s, const char *n, double *o) { Value x; if (!Find(s, n, 1, x)) return kFail; *o = x.f; return kOk; }
static int GetFloat(const Params *s, const char *n, float *o) { Value x; if (!Find(s, n, 1, x)) return kFail; *o = (float)x.f; return kOk; }
static int GetUll(const Params *s, const char *n, unsigned long long *o) { Value x; if (!Find(s, n, 1, x)) return kFail; *o = x.u; return kOk; }
static void Reset(Params *s) { std::lock_guard<std::mutex> l(s->m); s->v.clear(); }
// NVSDK_NGX_Parameter's functions in the order MSVC lays them out (overloads of one name reversed)
static const void *const kVt[17] = {
    (void *)SetVoid, (void *)SetVoid, (void *)SetVoid, (void *)SetInt, (void *)SetUint, (void *)SetDouble, (void *)SetFloat, (void *)SetUll,
    (void *)GetVoid, (void *)GetVoid, (void *)GetNone, (void *)GetInt, (void *)GetUint, (void *)GetDouble, (void *)GetFloat, (void *)GetUll,
    (void *)Reset };

struct Handle { unsigned id; };
static volatile LONG g_calls = 0, g_next = 0;
// Each starts with 16 plain bytes (nop): the presenter puts its hook there, and can't where a branch comes too early.
#define API extern "C" __declspec(dllexport) __attribute__((noinline, patchable_function_entry(16)))

API int BFITestGameStandIn() { return g_calls; }                       // how the test game knows this file from a real nvngx.dll
API int NVSDK_NGX_D3D12_AllocateParameters(Params **out) { if (!out) return kFail; *out = new Params; (*out)->vt = kVt; return kOk; }
API int NVSDK_NGX_D3D12_DestroyParameters(Params *p) { delete p; return kOk; }
API int NVSDK_NGX_D3D12_CreateFeature(ID3D12GraphicsCommandList *cl, int feature, Params *p, Handle **out)
{
    if (!cl || !p || !out || feature != 1) return kFail;
    *out = new Handle{ (unsigned)InterlockedIncrement(&g_next) };
    return kOk;
}
API int NVSDK_NGX_D3D12_ReleaseFeature(Handle *h) { delete h; return kOk; }
// Color comes in NON_PIXEL_SHADER_RESOURCE and Output in UNORDERED_ACCESS, as DLSS asks for.
API int NVSDK_NGX_D3D12_EvaluateFeature(ID3D12GraphicsCommandList *cl, const Handle *h, const Params *p, void *)
{
    if (!cl || !h || !p) return kFail;
    void *c = nullptr, *o = nullptr;
    if (GetVoid(p, "Color", &c) != kOk || GetVoid(p, "Output", &o) != kOk || !c || !o) return kFail;
    D3D12_RESOURCE_BARRIER b[2] = {};
    for (auto &x : b) { x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; x.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; }
    b[0].Transition.pResource = (ID3D12Resource *)c; b[0].Transition.StateBefore = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE; b[0].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    b[1].Transition.pResource = (ID3D12Resource *)o; b[1].Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; b[1].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
    cl->ResourceBarrier(2, b);
    cl->CopyResource((ID3D12Resource *)o, (ID3D12Resource *)c);
    for (auto &x : b) { const auto s = x.Transition.StateBefore; x.Transition.StateBefore = x.Transition.StateAfter; x.Transition.StateAfter = s; }
    cl->ResourceBarrier(2, b);
    InterlockedIncrement(&g_calls);
    return kOk;
}
