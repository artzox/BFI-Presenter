// common/bfi_lens_watch.h -- the lens of bfi_lens.h kept measured (1.0.80 t46, shared by DX11, DX12 and Vulkan since t47).
//
// Now and then the graphics card draws the finished picture and the one from before the lens at half size into memory the processor
// can read; a thread of its own at low priority compares them. The game never waits for it. Used from the game's present only.
#pragma once
#include "bfi_lens.h"
#include <atomic>
#include <cstdint>

namespace lens
{
constexpr int PW = NX, PH = 2 * NY;                      // the map as a texture: one float a texel, the x steps above the y steps, in uv
struct Watch
{
    struct One { Sum sum; Map map, now; int r = 0; bool said = false; } one[2];
    int  looks = 0, maps = 1;
    int  W = 0, H = 0;                                   // the size compared: half the frame's
    double nextT = 0.0;
    HANDLE thread = nullptr;
    volatile bool stop = false;
    std::atomic<bool> done{false};
    const uint8_t *data = nullptr; size_t pitch = 0; int ch = 2;   // rows of ch 16-bit values a pixel: 0 the finished picture, 1.. the earlier ones

    static DWORD WINAPI Run(LPVOID p) { ((Watch *)p)->Compare(); return 0; }
    void Compare()
    {
        Plane a, b;
        auto take = [&](Plane &p, int c)
        {
            p.w = W; p.h = H; p.v.resize((size_t)W * H);
            for (int y = 0; y < H && !stop; y++)
            {
                const uint16_t *s = (const uint16_t *)(data + (size_t)y * pitch) + c; float *o = &p.v[(size_t)y * W];
                for (int x = 0; x < W; x++) o[x] = s[x * ch] * (1.0f / 65535.0f);
            }
            if (!stop) Prepare(p);
        };
        take(a, 0);
        for (int i = 0; i < maps && !stop; i++) { take(b, 1 + i); if (!stop) Look(a, b, one[i].sum, &stop); }
        done = true;
    }
    bool Start(const void *d, size_t rowPitch, int channels, int n)
    {
        data = (const uint8_t *)d; pitch = rowPitch; ch = channels; maps = n; stop = false; done = false;
        thread = CreateThread(nullptr, 0, Run, this, CREATE_SUSPENDED, nullptr);
        if (!thread) return false;
        SetThreadPriority(thread, THREAD_PRIORITY_LOWEST); ResumeThread(thread);
        return true;
    }
    // After done: which maps are new and to be handed to the shaders (bit 0, 1), or no longer to be used (r 1: no lens)
    int Finish(double now)
    {
        WaitForSingleObject(thread, INFINITE); CloseHandle(thread); thread = nullptr; done = false; data = nullptr;
        looks++;
        int fresh = 0; bool known = true;
        for (int i = 0; i < maps; i++) { if (Decide(one[i], i)) fresh |= 1 << i; known = known && one[i].r != 0; }
        nextT = now + (looks < 8 ? 0.5 : known ? 10.0 : looks < 60 ? 1.0 : 5.0);
        return fresh;
    }
    bool Decide(One &o, int i)
    {
        if (o.sum.gone >= 2) { o.sum = Sum(); looks = 0; return false; }   // bent another way now: measured anew, the old map until then
        const int r = Make(o.sum, o.map);
        if (r == 0) return false;
        float most = 0.0f;
        for (int y = 0; y < NY; y++) for (int x = 0; x < NX; x++) for (int c = 0; c < 2; c++) most = std::max(most, std::fabs(o.map.d[y][x][c] - o.now.d[y][x][c]));
        const bool fresh = r == 2 && (o.r != 2 || most > 0.6f);
        if (fresh) o.now = o.map;
        if (r != o.r || !o.said)
        {
            o.said = true;
            const char *what = maps > 1 && i == 0 ? "the game's HUD" : "the frame from before ReShade's effects";
            if (r == 2) LOGI("BFI Presenter: %s is bent in the finished picture, by up to %.0f pixels (a lens or curved screen, e.g. in a ReShade effect) -- followed (FrameWarpHudLens)", what, o.map.most);
            else LOGI("BFI Presenter: %s lies in the finished picture where it was drawn (no lens)", what);
        }
        o.r = r;
        return fresh;
    }
    void Pack(int i, float *t) const                     // PW x PH floats, in uv
    {
        for (int c = 0; c < 2; c++) for (int y = 0; y < NY; y++) for (int x = 0; x < NX; x++) t[(c * NY + y) * PW + x] = one[i].now.d[y][x][c] / (2.0f * (c ? H : W));
    }
    void Halt() { stop = true; if (thread) { WaitForSingleObject(thread, INFINITE); CloseHandle(thread); thread = nullptr; } stop = false; done = false; data = nullptr; }
    void Reset() { Halt(); for (One &o : one) o = One(); looks = 0; nextT = 0.0; W = H = 0; }
};
}
