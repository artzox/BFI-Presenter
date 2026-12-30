// BFI Presenter -- the two displays drawn on the finished frame that frame warp and the pictures between two frames leave where they are, as
// the Vulkan layer's shaders get them (1.0.80 t60; its push constants have two words for them): BFI Presenter's own in steps of 4 pixels, and
// ReShade's (clock, frame rate, other add-ons' lines), which sits in a corner: that corner, and how far it reaches in, in steps of 8.
#pragma once
#include <algorithm>
#include <cstdint>

namespace osdrect
{
static uint32_t U(double v, uint32_t most) { return v <= 0.0 ? 0u : v >= (double)most ? most : (uint32_t)v; }
// own, rs: left, top, right, bottom in pixels of the frame (nullptr: not there); W, H its size
static void Pack(const float *own, const float *rs, uint32_t W, uint32_t H, uint32_t &a, uint32_t &b)
{
    a = b = 0;
    if (own && own[2] > own[0]) { a = U(own[0] / 4.0, 2047) | U(own[1] / 4.0, 2047) << 11; b = U(own[2] / 4.0 + 0.999, 2047) | U(own[3] / 4.0 + 0.999, 2047) << 11; }
    if (rs && rs[2] > rs[0])
    {
        const bool right = rs[0] + rs[2] > (float)W, low = rs[1] + rs[3] > (float)H;
        const double w = right ? W - rs[0] : rs[2], h = low ? H - rs[1] : rs[3];
        a |= ((right ? 1u : 0u) | (low ? 2u : 0u)) << 22 | U(h / 8.0 + 0.999, 255) << 24; b |= U(w / 8.0 + 0.999, 1023) << 22;
    }
}
}
