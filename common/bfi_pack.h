// BFI Presenter -- packing for the frame capture (dx/bfi_capture.h, tools/capture-test): a picture, motion vectors or depth,
// each value predicted from its neighbours and the difference coded with an adaptive binary range coder. Lossless.
#pragma once
#include <cstdint>
#include <cstddef>
#include <vector>
#include <cstring>
namespace bfipack
{
struct Model { std::vector<uint16_t> p; Model() : p((size_t)4 * 4 * 24 * 256, 1024) {} };
struct Enc
{
    std::vector<uint8_t> &o; uint64_t low = 0; uint32_t range = 0xFFFFFFFFu; uint8_t cache = 0; uint64_t cs = 1;
    explicit Enc(std::vector<uint8_t> &v) : o(v) {}
    void Shift()
    {
        if ((uint32_t)low < 0xFF000000u || (low >> 32))
        {
            uint8_t t = cache;
            do { o.push_back((uint8_t)(t + (uint8_t)(low >> 32))); t = 0xFF; } while (--cs);
            cache = (uint8_t)((uint32_t)low >> 24);
        }
        cs++;
        low = (uint32_t)low << 8;
    }
    int Bit(uint16_t &p, int b)
    {
        const uint32_t m = (range >> 11) * p;
        if (!b) { range = m; p = (uint16_t)(p + ((2048 - p) >> 5)); } else { low += m; range -= m; p = (uint16_t)(p - (p >> 5)); }
        while (range < (1u << 24)) { range <<= 8; Shift(); }
        return b;
    }
    void End() { for (int i = 0; i < 5; i++) Shift(); }
};
struct Dec
{
    const uint8_t *d, *e; uint32_t range = 0xFFFFFFFFu, code = 0;
    uint8_t Next() { return d < e ? *d++ : 0; }
    Dec(const uint8_t *b, size_t n) : d(b), e(b + n) { for (int i = 0; i < 5; i++) code = (code << 8) | Next(); }
    int Bit(uint16_t &p, int)
    {
        const uint32_t m = (range >> 11) * p; int b;
        if (code < m) { range = m; p = (uint16_t)(p + ((2048 - p) >> 5)); b = 0; } else { code -= m; range -= m; p = (uint16_t)(p - (p >> 5)); b = 1; }
        while (range < (1u << 24)) { code = (code << 8) | Next(); range <<= 8; }
        return b;
    }
};
// w * h values of ch channels (interleaved), each `bytes` (2 or 4) wide. The first channel is coded as it is, the others as the
// difference from it when `diff`.
template <class C, bool kEnc> static void Code(C &c, std::vector<uint32_t> &v, uint32_t w, uint32_t h, int ch, int bytes, bool diff)
{
    Model M; const uint32_t mask = bytes == 4 ? 0xFFFFFFFFu : 0xFFFFu; const int sh = bytes == 4 ? 0 : 16;
    if (kEnc && diff) for (size_t i = 0; i < (size_t)w * h; i++) for (int k = 1; k < ch; k++) v[i * ch + k] = (v[i * ch + k] - v[i * ch]) & mask;
    std::vector<uint8_t> above((size_t)w * ch, 0);
    for (uint32_t y = 0; y < h; y++)
    {
        uint8_t left[4] = {};
        for (uint32_t x = 0; x < w; x++)
            for (int k = 0; k < ch; k++)
            {
                uint32_t &q = v[((size_t)y * w + x) * ch + k];
                const int64_t a = x ? (int64_t)(&q)[-ch] : 0, b = y ? (int64_t)(&q)[-(ptrdiff_t)((size_t)w * ch)] : a, d = x && y ? (int64_t)(&q)[-(ptrdiff_t)((size_t)w * ch) - ch] : (y ? b : a);
                const int64_t A = x ? a : b, mx = A > b ? A : b, mn = A < b ? A : b;
                const uint32_t pr = (uint32_t)(d >= mx ? mn : d <= mn ? mx : A + b - d) & mask;
                const int cls = (left[k] + above[(size_t)x * ch + k] + 1) / 2;        // how large the differences beside it were (bits)
                uint32_t z = 0;
                if (kEnc) { const int32_t r = (int32_t)((q - pr) << sh) >> sh; z = (((uint32_t)r << 1) ^ (uint32_t)(r >> 31)) & mask; }
                uint32_t out = 0;
                for (int B = bytes - 1; B >= 0; B--)
                {
                    const int cx = out ? 23 : (cls < 22 ? cls : 22);
                    uint16_t *p = &M.p[(((size_t)k * 4 + B) * 24 + cx) * 256];
                    uint32_t n = 1; const uint32_t byte = (z >> (8 * B)) & 255u;
                    for (int i = 7; i >= 0; i--) n = (n << 1) | (uint32_t)c.Bit(p[n], (int)((byte >> i) & 1u));
                    out = (out << 8) | (n & 255u);
                }
                if (!kEnc) q = (pr + ((out >> 1) ^ (0u - (out & 1u)))) & mask;
                uint8_t bits = 0; for (uint32_t t = out; t; t >>= 1) bits++;
                left[k] = above[(size_t)x * ch + k] = bits;
            }
    }
    if (!kEnc && diff) for (size_t i = 0; i < (size_t)w * h; i++) for (int k = 1; k < ch; k++) v[i * ch + k] = (v[i * ch + k] + v[i * ch]) & mask;
}
inline void Pack(std::vector<uint8_t> &o, std::vector<uint32_t> &v, uint32_t w, uint32_t h, int ch, int bytes, bool diff) { Enc e(o); Code<Enc, true>(e, v, w, h, ch, bytes, diff); e.End(); }
inline void Unpack(const uint8_t *b, size_t n, std::vector<uint32_t> &v, uint32_t w, uint32_t h, int ch, int bytes, bool diff) { v.assign((size_t)w * h * ch, 0); Dec d(b, n); Code<Dec, false>(d, v, w, h, ch, bytes, diff); }
}
