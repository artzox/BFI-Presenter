// ============================================================================
// BFI Presenter -- frame warp, Direct3D 12 side: motion between the last two frames, measured on the GPU
//
// Copyright (C) 2026 artzox -- https://github.com/artzox/BFI-Presenter
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the presenter needs to show a frame moved ahead along its own motion (see common/bfi_warpclock.h for when
// and how far):
//
//   1. Each new frame, once: its brightness at 1/4 size, and four more levels each half the size before (a pyramid).
//      One pass over the frame and four tiny ones. The pyramid of the frame shown before is kept.
//   2. Only when a frame is about to be shown moved: where each part of the newer frame was in the older one,
//      coarse to fine. The smallest level tries every offset within 3 pixels (192 pixels of the game frame at 4K);
//      each finer level starts from the level above (its own vector and its four neighbours', and no motion at all)
//      and refines by a pixel, then half a pixel (the last level down to an eighth). Where the last level finds the
//      picture unchanged from the frame before, the motion is none: a HUD stays put. Matching is by a 9-tap patch. The result is one vector per 8x8
//      (or 4x4) block of the game frame with a confidence: where nothing matched (uncovered background, a cut) the
//      picture is left where it is.
//      A last pass evens the vectors out among neighbours that agree (a block's match is only good to a pixel or two).
//   3. The per-refresh shader reads that texture (t3) and takes each pixel from further back along its motion --
//      except what is the same pixel for pixel in the frame shown before (t4): that stands still on the screen
//      (HUD, text, crosshair) and is shown as rendered.
//
// No game data is needed (no motion vectors, depth or camera): it works on the finished picture, HUD and ReShade
// effects included -- and has their limits: see docs/settings-guide.md, "Frame warp". Where the game hands its
// upscaler its motion vectors and depth (Streamline), PSWarpGame below makes the motion texture from those instead.
//
// Uses the presenter's root signature (b0 constants, t0-t4 one SRV each, s0 linear clamp) and its vertex shader.
// ============================================================================
#pragma once

static const char kWarpShader[] = R"HLSL(
cbuffer W : register(b0)
{
    float2 texel;    // 1 / size of the level being drawn
    float2 texel2;   // brightness pass: 1 / size of the game frame; motion pass: 1 / size of the coarser level;
                     // evening-out pass for whole-picture motion: 1 / size of the level the vectors come from
    uint   wmode;    // brightness pass: 1 = the frame is linear (scRGB); motion pass: 1 = start from the coarser level,
                     // +2 = the last level, +4 = t3 holds the motion of the pair before (it ended at this pair's older
                     // frame), +8 = patches compared without their own brightness (1.0.62), +16 = the smallest level: tc holds the camera's turn (1.0.80), +32 = the others then. Evening-out pass: 1 = whole-picture motion
};
Texture2D<float4> ta : register(t0);   // brightness: the game frame / the finer level. Motion: this level, newer frame
Texture2D<float4> tb : register(t1);   // motion: this level, older frame
Texture2D<float4> tc : register(t2);   // motion: the coarser level's vectors
Texture2D<float4> td : register(t3);   // motion: the pair before's motion, evened out (1.0.62; wmode +4)
SamplerState linClamp : register(s0);

float WLuma(float3 c)
{
    float y = dot(max(c, 0.0), float3(0.2126, 0.7152, 0.0722));
    return wmode == 1 ? sqrt(y / (y + 1.0)) : y;       // linear light: compressed, so dark and bright areas match alike
}

// The frame's brightness at a quarter of its size: 4 bilinear taps, each the mean of 2x2 pixels.
float4 PSWarpLuma(float4 pos : SV_Position) : SV_Target
{
    float2 uv = pos.xy * texel;
    float y = WLuma(ta.SampleLevel(linClamp, uv + texel2 * float2(-1.0, -1.0), 0).rgb)
            + WLuma(ta.SampleLevel(linClamp, uv + texel2 * float2( 1.0, -1.0), 0).rgb)
            + WLuma(ta.SampleLevel(linClamp, uv + texel2 * float2(-1.0,  1.0), 0).rgb)
            + WLuma(ta.SampleLevel(linClamp, uv + texel2 * float2( 1.0,  1.0), 0).rgb);
    return float4(0.25 * y, 0.0, 0.0, 1.0);
}

// The next level: half the size (one bilinear tap between four pixels).
float4 PSWarpDown(float4 pos : SV_Position) : SV_Target
{
    return float4(ta.SampleLevel(linClamp, pos.xy * texel, 0).r, 0.0, 0.0, 1.0);
}

#define PULL 0.05
static const float2 kTap[9] = {
    float2(-1.5, -1.5), float2(0.0, -1.5), float2(1.5, -1.5),
    float2(-1.5,  0.0), float2(0.0,  0.0), float2(1.5,  0.0),
    float2(-1.5,  1.5), float2(0.0,  1.5), float2(1.5,  1.5) };

// How badly the patch around uv in the newer frame matches the older frame f further back (f in uv).
float PatchCostRaw(float2 uv, float2 f, float cur[9])
{
    float c = 0.0;
    for (int i = 0; i < 9; i++) c += abs(cur[i] - tb.SampleLevel(linClamp, uv + kTap[i] * texel - f, 0).r);
    return c;
}
// 1.0.62 (wmode +8): each patch without its own mean brightness, so a light flickering, a fade or a flash over the
// picture doesn't spoil the match; a quarter of the brightness difference still counts (a flat area of a different
// brightness is not the same place). The same scale as the raw cost where the brightness is the same.
float PatchCost(float2 uv, float2 f, float cur[9], float curMean)
{
    if ((wmode & 8) == 0) return PatchCostRaw(uv, f, cur);
    float o[9];
    float m = 0.0;
    for (int i = 0; i < 9; i++) { o[i] = tb.SampleLevel(linClamp, uv + kTap[i] * texel - f, 0).r; m += o[i]; }
    m *= (1.0 / 9.0);
    float c = 0.0;
    for (int k = 0; k < 9; k++) c += abs((cur[k] - curMean) - (o[k] - m));
    return c + 2.25 * abs(curMean - m);
}

// 1.0.80 t40: one turn of the camera for the whole picture. Each patch looks for itself, and in tiles, bricks or a fence many places match equally
// well: every part of the wall chose another one, and the pattern swam when the camera turned (tiled rooms: 78 pixels off on average, 14 with
// this; Control, a fast turn: 275 and 40). One turn has to fit everywhere at once, and with perspective a wrong one doesn't: the whole picture
// decides it, and the patches start from it. Little pictures of tries, one try a pixel: x, y = the motion in the middle (uv), z = the
// picture's height to the eye's distance (field of view), w = how badly it fits.
// wmode 0: 49 x 17 turns for three fields of view, on the smallest level; 1 and 2: 9 x 9 around the best of those, finer, twice; 3: the best;
// 4 (after 0): the best of each 7 x 7.
float2 CamMove(float2 uv, float4 m, float ar)
{
    const float2 p = (uv - 0.5) * float2(ar, 1.0) / m.z;
    return float2(m.x * (1.0 + p.x * p.x) + m.y / ar * p.x * p.y, m.y * (1.0 + p.y * p.y) + m.x * ar * p.x * p.y);
}
float CamCost(float4 m, float ar, int2 n)
{
    float s = 0.0, k = 0.0;
    [loop] for (int j = 0; j < n.y; j++)
        [loop] for (int i = 0; i < n.x; i++)
        {
            const float2 uv = (float2(float(i), float(j)) + 0.5) / float2(n), o = uv - CamMove(uv, m, ar);
            if (o.x < 0.0 || o.y < 0.0 || o.x > 1.0 || o.y > 1.0) continue;
            s += min(abs(ta.SampleLevel(linClamp, uv, 0).r - tb.SampleLevel(linClamp, o, 0).r), 0.12);   // (at most this: someone walking, a HUD)
            k += 1.0;
        }
    return k > 0.35 * float(n.x * n.y) ? s / k : 9.0;
}
float4 CamBest(int2 at, int2 n)
{
    float4 b = float4(0.0, 0.0, 1.0, 100.0);
    [loop] for (int j = 0; j < n.y; j++) [loop] for (int i = 0; i < n.x; i++) { const float4 c = tc.Load(int3(at + int2(i, j), 0)); if (c.w < b.w) b = c; }
    return b;
}
float4 Cam(int2 q)
{
    const float ar = texel.y / texel.x;
    if (wmode == 3u) return CamBest(int2(0, 0), int2(27, 9));
    if (wmode == 4u) return CamBest(q * 7, int2(7, q.y > 6 ? 2 : 7));   // (t41: the best of each 7 x 7 first: every one of the next step's 243 went through all 2499)
    if (wmode == 0u)
    {
        const int k = q.y / 17;
        const int2 o = int2(q.x - 24, q.y - 17 * k - 8);
        float4 m = float4(float2(o) / 90.0 / float2(ar, 1.0), k == 0 ? 0.7 : k == 1 ? 1.0 : 1.6, 0.0);
        m.w = CamCost(m, ar, int2(24, 14)) + 0.0002 * length(float2(o));
        return m;
    }
    const bool fine = wmode == 2u;
    float4 m; if (fine) m = CamBest(int2(0, 0), int2(27, 9)); else m = CamBest(int2(0, 0), int2(7, 8));
    const int k = q.x / 9;
    m.xy += float2(int2(q.x - 9 * k, q.y) - 4) * (fine ? 1.0 / 1440.0 : 1.0 / 360.0) / float2(ar, 1.0);
    m.z *= 1.0 + float(k - 1) * (fine ? 0.08 : 0.2);
    m.w = CamCost(m, ar, int2(32, 18));
    return m;
}
float4 PSWarpCam(float4 pos : SV_Position) : SV_Target { return Cam(int2(pos.xy)); }

// Motion: xy = how far the picture at this point moved from the older frame to the newer one (uv), z = confidence.
float4 PSWarpFlow(float4 pos : SV_Position) : SV_Target
{
    float2 uv = pos.xy * texel;
    float cur[9];
    float curMean = 0.0;
    for (int i = 0; i < 9; i++) { cur[i] = ta.SampleLevel(linClamp, uv + kTap[i] * texel, 0).r; curMean += cur[i]; }
    curMean *= (1.0 / 9.0);
    float2 best = float2(0.0, 0.0);
    float2 lead = float2(0.0, 0.0);                      // what the level above found here
    // The last level: where the picture is the same as in the frame before, nothing moved -- or nothing that can be
    // seen moving (a flat area). A HUD over a moving scene stays exactly where it is, fine text included, which the
    // levels above can't tell from its background. (Compared as it is, brightness included.)
    // (w = 0: no motion was measured here; whole-picture motion leaves these out of its average.)
    if ((wmode & 2) != 0 && PatchCostRaw(uv, best, cur) < 0.03) return float4(0.0, 0.0, 1.0, 0.0);
    float bestC = PatchCost(uv, best, cur, curMean);     // standing still
    // 1.0.62 (wmode +4): the motion found for the pair before here -- motion mostly carries on, and a fast pan beyond
    // the smallest level's reach is found from it. A little dearer than the level above's own vector.
    const bool prior = (wmode & 4) != 0;
    const float2 pf = prior ? td.SampleLevel(linClamp, uv, 0).xy : float2(0.0, 0.0);
    if ((wmode & 1) == 0)
    {
        // the smallest level: standing still unless an offset is clearly better
        for (int y = -3; y <= 3; y++)
        {
            for (int x = -3; x <= 3; x++)
            {
                float2 o = float2(x, y);
                float c = PatchCost(uv, o * texel, cur, curMean) + 0.01 + 0.004 * length(o);
                if (c < bestC) { bestC = c; best = o * texel; }
            }
        }
        if (prior)
        {
            float c = PatchCost(uv, pf, cur, curMean) + 0.005;
            if (c < bestC) { bestC = c; best = pf; }
        }
        if ((wmode & 16) != 0)                           // t40: the camera's turn, unless something else matches far better
        {
            const float2 f = CamMove(uv, tc.Load(int3(0, 0, 0)), texel.y / texel.x);
            float c = PatchCost(uv, f, cur, curMean);
            if (c < bestC + 0.3) { bestC = c; best = f; }
        }
        lead = best;                                     // refined around what was found
    }
    else
    {
        static const float2 kN[5] = { float2(0.0, 0.0), float2(1.0, 0.0), float2(-1.0, 0.0), float2(0.0, 1.0), float2(0.0, -1.0) };
        // The level above already found this area's motion: it is kept unless standing still or a neighbour's
        // motion matches clearly better. (Preferring "still" here left low-contrast areas behind in a pan.)
        // t40 (wmode +32, with the camera's turn found): standing still has to match far better. On plain tiles or a flat wall it matches
        // about as well as anything, and held patches of a moving wall in place; what is the same in both frames is held further up.
        bestC += (wmode & 32) != 0 ? 0.15 : 0.01;
        for (int k = 0; k < 5; k++)
        {
            float2 f = tc.SampleLevel(linClamp, uv + kN[k] * texel2, 0).xy;
            if (k == 0) lead = f;
            float c = PatchCost(uv, f, cur, curMean) + (k == 0 ? 0.0 : 0.01);
            if (c < bestC) { bestC = c; best = f; }
        }
        if (prior)
        {
            float c = PatchCost(uv, pf, cur, curMean) + 0.01;
            if (c < bestC) { bestC = c; best = pf; }
        }
    }
    static const float2 kR[8] = { float2(-1.0, -1.0), float2(0.0, -1.0), float2(1.0, -1.0), float2(-1.0, 0.0),
                                  float2(1.0, 0.0), float2(-1.0, 1.0), float2(0.0, 1.0), float2(1.0, 1.0) };
    // a pixel, then half a pixel; the last level goes on to an eighth (one pixel of the game frame at 1/8 size)
    float stepPx = 1.0;
    int rounds = (wmode & 2) != 0 ? 4 : 2;
    for (int r = 0; r < rounds; r++)
    {
        float2 base = best;
        for (int k = 0; k < 8; k++)
        {
            float2 f = base + kR[k] * (stepPx * texel);
            // Going more than half a pixel from what the level above found costs a little per pixel: in a repeating
            // pattern (stripes, a fence, tiles) many offsets match equally well, and the larger area's motion is
            // the right one. Within half a pixel the refinement is free.
            float c = PatchCost(uv, f, cur, curMean) + 0.01 + 0.004 * stepPx + PULL * max(length((f - lead) / texel) - 0.5, 0.0);
            if (c < bestC) { bestC = c; best = f; }
        }
        stepPx *= 0.5;
    }
    // Confidence from the match itself: full below a mean difference of 0.04 per tap, none from 0.10.
    float conf = saturate((0.10 - bestC / 9.0) / 0.06);
    return float4(best, conf, 1.0);
}

// The motion evened out for the whole picture (ta = the 1/8 level's vectors, the target is the 1/32 level's size):
// the mean of all the vectors within about a block and a half of this one (a 7x7 grid of taps, soft weights), leaving out the places
// where nothing was measured. The motion then changes only gradually across the screen -- the camera's motion, with
// its depth -- so nothing can tear or wobble; what moves on its own is carried with its surroundings.
float4 PSWarpSmooth(float4 pos : SV_Position) : SV_Target
{
    float2 sum = float2(0.0, 0.0);
    float wsum = 0.0;
    for (int y = -3; y <= 3; y++)
    {
        for (int x = -3; x <= 3; x++)
        {
            float4 n = ta.SampleLevel(linClamp, (pos.xy + 0.5 * float2(x, y)) * texel, 0);
            float g = exp(-float(x * x + y * y) / 6.0);
            sum += n.xy * g;                   // places with nothing measured hold 0, 0 and w 0
            wsum += n.w * g;
        }
    }
    if (wsum <= 0.02) return float4(0.0, 0.0, 1.0, 0.0);
    // Once more, counting each vector by how well it agrees with that mean (within about two pixels of the 1/8
    // level): a few wrong matches, or something small moving on its own, then don't pull the whole area off.
    float2 m = sum / wsum;
    float2 sum2 = float2(0.0, 0.0);
    float wsum2 = 0.0;
    for (int y2 = -3; y2 <= 3; y2++)
    {
        for (int x2 = -3; x2 <= 3; x2++)
        {
            float4 n = ta.SampleLevel(linClamp, (pos.xy + 0.5 * float2(x2, y2)) * texel, 0);
            if (n.w > 0.001)
            {
                float2 d = (n.xy / n.w - m) / (texel2 * 2.0);
                float g = exp(-float(x2 * x2 + y2 * y2) / 6.0) * exp(-dot(d, d) * 0.5) * n.w;
                sum2 += (n.xy / n.w) * g;
                wsum2 += g;
            }
        }
    }
    return wsum2 > 1e-4 ? float4(sum2 / wsum2, 1.0, 1.0) : float4(m, 1.0, 1.0);
}

// ---- The game's own motion (test): where the game hands its upscaler motion vectors and depth (Streamline / DLSS),
// they are turned into the same kind of motion texture (at the game's vector size, at most half the game frame), at the game's Present, on the
// game's queue (dx/bfi_presenter.cpp, namespace gmo). xy = how far the picture at this point moved from the frame
// before to this one (uv), z = 1 where the game's vector is valid, w = how near the point is (0 far .. 1 near).
cbuffer G : register(b1)
{
    float2 gOutTexel;     // 1 / size of the motion texture written
    float2 gMvScale;      // the game's motion-vector scale (Streamline's mvecScale: to uv)
    float4 gMvMap;        // screen uv -> motion-vector texel: xy scale, zw offset (texels)
    float4 gDepthMap;     // screen uv -> depth texel
    float  gMvInvalid;    // the value the game writes where a vector is not valid
    uint   gFlags;        // 1 depth reversed (near = 1), 2 depth available, 4 the HUD mask (t7) is valid, 8 the frame is linear (scRGB),
                          // bits 16-19: how far the vectors are dilated, in half depth texels (0-10 = 0-5 texels; 1.0.56),
                          // 1048576 automatic dilation (1.0.58: bits 16-19 the most, gDilAhead how far frames are moved)
    float  gPerRendered;  // shown frames per rendered one (frame generation; 1 without): gMvScale * this = a rendered frame's motion
    float  gPrevOk;       // 1 = t11 holds the vectors of the rendered frame before
    float4 gHMap;         // screen uv -> the game's HUD-less picture's texel
    float  gHudThr;       // HUD mask: a difference above this is HUD
    uint   gHudMode;      // how the frame and the HUD-less picture are compared: 0 as they are (the same encoding);
                          // 1 the frame is HDR10 (PQ, BT.2020) and the picture linear scRGB (BT.709); 2 the frame is
                          // sRGB-encoded and the picture linear
    float  gDilAhead;     // automatic dilation (1.0.58): the most a frame was moved lately, in rendered frames' motion
    float  gLayerKind;    // the HUD layer pass (1.0.59): 0 from the HUD-less picture alone, 1 the game's HUD colour and transparency,
                          // 2 its HUD transparency with the HUD-less picture
    float4 gUMap;         // screen uv -> the game's HUD buffer's texel (1.0.59)
    float4 gBend;         // 1.0.66, FrameWarpHudCurve: x how much the game bends its HUD texture onto the screen (0 flat), y width / height, z 1 = in use, w 1 = HudCaptureAfterHud (t11)
    float4 gBend2;        // t4: x, y its scale across and down (1 as it is), z, w how far it is moved (uv)
};
// 1.0.66: where on the game's (flat) HUD texture a point of the screen comes from, for a game that bends its HUD onto the screen
// from the middle out (the Exodus demo: a curved display) -- r^2 1 in the corners, the width corrected to round
float2 HudBend(float2 uv)
{
    if (gBend.z == 0.0) return uv;
    const float2 d = uv - gBend2.zw - 0.5;
    const float2 e = d * float2(gBend.y, 1.0);
    const float r2 = dot(e, e) / (0.25 * (gBend.y * gBend.y + 1.0));
    return 0.5 + d / (max(gBend2.xy, 0.1) * (1.0 + gBend.x * r2));
}
Texture2D<float2> gMv    : register(t5);
Texture2D<float>  gDepth : register(t6);
Texture2D<float>  gHud   : register(t7);   // HUD mask (1 = HUD), the size of the motion texture
Texture2D<float4> hFinal : register(t8);   // HUD mask pass: the game's finished frame
Texture2D<float4> hLess  : register(t9);   // and its HUD-less picture
Texture2D<float>  hPrev  : register(t10);  // and the raw difference found at the Present before
Texture2D<float2> gMvPrev : register(t11); // the vectors of the rendered frame before (same size and format)
Texture2D<float4> hUi    : register(t12);  // the HUD layer pass (1.0.59): the game's HUD colour and transparency, or its transparency alone (r)

// 1.0.80 t46: how far from a place in the finished picture its place in the frame before a lens lies, in uv (common/bfi_lens.h: 33 x 19, the x
// steps above the y steps; gFlags & 536870912). In t7 for the HUD layer's pass and the bend, in t12 for the motion's.
#define LENS(name, tex) float2 name(float2 uv) \
{ \
    const float2 t = clamp(uv * float2(33.0, 19.0) - 0.5, 0.0, float2(32.0, 18.0)); \
    const int2 i = min(int2(t), int2(31, 17)); \
    const float2 f = t - float2(i); \
    float2 r; \
    r.x = lerp(lerp(tex.Load(int3(i, 0)).x, tex.Load(int3(i + int2(1, 0), 0)).x, f.x), lerp(tex.Load(int3(i + int2(0, 1), 0)).x, tex.Load(int3(i + int2(1, 1), 0)).x, f.x), f.y); \
    r.y = lerp(lerp(tex.Load(int3(i + int2(0, 19), 0)).x, tex.Load(int3(i + int2(1, 19), 0)).x, f.x), lerp(tex.Load(int3(i + int2(0, 20), 0)).x, tex.Load(int3(i + int2(1, 20), 0)).x, f.x), f.y); \
    return r; \
}
LENS(LensAt, gHud)
LENS(LensMv, hUi)
float GNear(float2 uv)                               // how near the point at uv is (0 far .. 1 near)
{
    uint w, h;
    gDepth.GetDimensions(w, h);
    const float d = gDepth.Load(int3(clamp(int2(uv * gDepthMap.xy + gDepthMap.zw), int2(0, 0), int2(w, h) - 1), 0));
    return (gFlags & 1) != 0 ? d : 1.0 - d;
}
float4 PSWarpGame(float4 pos : SV_Position) : SV_Target
{
    // One vector per texel, from the game's vector at its centre (the texture is the size of the game's vectors, or
    // half the frame: no spreading of one vector over its neighbours, which bent thin things).
    float2 uv = pos.xy * gOutTexel;
    // 1.0.80 t47: with a lens in the finished picture, everything of the game's (vectors, depth, HUD mask) is where this place was before it
    const bool lens = (gFlags & 536870912u) != 0;
    float2 bend = float2(0.0, 0.0);
    [branch] if (lens) { bend = LensMv(uv); uv = saturate(uv + bend); }
    // HUD: no motion, and marked (w = -1) so the presenter neither moves it nor takes a moved pixel from it
    if ((gFlags & 4) != 0 && gHud.Load(int3(int2(lens ? uv / gOutTexel : pos.xy), 0)) > 0.5) return float4(0.0, 0.0, 0.0, -1.0);
    uint mw, mh, dw, dh;
    gMv.GetDimensions(mw, mh);
    gDepth.GetDimensions(dw, dh);
    int2 mq = clamp(int2(uv * gMvMap.xy + gMvMap.zw), int2(0, 0), int2(mw, mh) - 1);
    float2 m = gMv.Load(int3(mq, 0));
    bool mOk = !(m.x == gMvInvalid || m.y == gMvInvalid || any(isnan(m)));
    // t65: vectors from the camera: 1000 added marks what moves by itself; under it is its motion if it stood still in the world
    const bool cam = (gFlags & 1073741824u) != 0;
    float2 stood = float2(0.0, 0.0);
    [branch] if (cam && m.x > 500.0) { mOk = false; stood = m - 1000.0; }
    float nearv = 0.0;
    if ((gFlags & 2) != 0)
    {
        int2 dq = clamp(int2(uv * gDepthMap.xy + gDepthMap.zw), int2(0, 0), int2(dw, dh) - 1);
        float d = gDepth.Load(int3(dq, 0));
        nearv = (gFlags & 1) != 0 ? d : 1.0 - d;
        // Dilation (FrameWarpGameDilate, 1.0.48): the vector of the nearest point within R depth texels around this one (8 directions),
        // as DLSS and NVIDIA's Reflex 2 capture (cuda_capture_mv_dilate_kernel) do. The game's vectors are at its render
        // size, so along the edge of something in front the frame's pixels took the background's vector: the edge stayed
        // behind (doubled outlines, a smear on filled flashes). Now the edge moves with what it belongs to.
        // 1.0.56: in half texels up to 5, the rings spread evenly out to the reach
        const float Rf = float(((gFlags >> 16) & 15u) + ((gFlags & 4194304u) != 0 ? 16u : 0u)) * 0.5;   // how far, in depth texels (FrameWarpGameDilate: 0 off .. 10; 5 until 1.0.77)
        // 1.0.58, automatic (FrameWarpGameDilateAuto): how far the edge of something in front ends up from where its
        // vector is is its motion against what is behind it, times how far the frame is moved -- a nearer point's
        // vector is taken only within 1 texel (the render size) plus that, up to Rf; rings every half texel (at most 10: above a
        // reach of 5 they spread out)
        // 1.0.77: or its motion on the screen, where that is less. A character the camera follows stands still on the screen
        // while the background passes behind him: nothing of him is left behind, and the wide rim only held the background
        // around him (picture test, 1080p: error 2.1 -> 1.3); crossing the screen he needs all of it
        const bool dAuto = (gFlags & 1048576u) != 0;
        const float2 m0 = m;
        // 1.0.76 test (gFlags & 2097152, FrameWarpContactEdges; as the Vulkan layer t26-t28): only a point clearly (3%) nearer,
        // and not one on a surface that keeps coming nearer past it (the ground: where a foot or a car meets it, the ground just
        // in front is nearer and its motion was taken over the edge -- the lower outline slid off with the ground)
        const float nearC = nearv;
        const bool contact = (gFlags & 2097152u) != 0;
        // 1.0.77: the rim of that edge -- ground texels right beside something standing on it hold the last row of its pixels too
        // (the vectors are coarser than the frame, and the edge is antialiased), and went off with the ground: a dark line
        // under a car. A neighbour at about the same distance that moves differently and is upright (its depth stays where
        // the ground's keeps changing on this side): this texel stays with it.
        bool rim = false;
        if (contact && Rf > 0.0 && mOk)
        {
            const float2 dt1 = 1.0 / gDepthMap.xy;
            static const int2 rd[8] = { int2(0, -1), int2(0, 1), int2(1, 0), int2(-1, 0), int2(1, -1), int2(-1, -1), int2(1, 1), int2(-1, 1) };
            [loop] for (int e = 0; e < 8 * 1 && !rim; e++)
            {
                const float2 dir = float2(rd[e & 7]) * dt1;
                const float2 nu = uv + dir * float((e >> 3) + 1);
                const float nn = GNear(nu);
                if (abs(nn - nearC) > 0.03 * nearC) continue;
                const int2 nm = clamp(int2(nu * gMvMap.xy + gMvMap.zw), int2(0, 0), int2(mw, mh) - 1);
                const float2 mn = gMv.Load(int3(nm, 0));
                if (mn.x == gMvInvalid || mn.y == gMvInvalid || any(isnan(mn)) || (cam && mn.x > 500.0)) continue;
                const float2 px = gDepthMap.xy * gPerRendered;
                if (length((mn - m0) * gMvScale * px) < max(1.0, 0.25 * length(m0 * gMvScale * px))) continue;
                const float here = abs(GNear(uv - dir * 3.0) - nearC), there = abs(GNear(nu + dir * 3.0) - nn);
                if (here < 0.003 * nearC || there > 0.5 * here) continue;   // along the ground's own rows nothing tells them apart
                rim = true; m = mn; nearv = max(nearv, nn);
            }
        }
        if (Rf > 0.0 && mOk && !rim)
        {
            bool own = false;
            const float2 dt = 1.0 / gDepthMap.xy;          // one depth texel, in screen uv
            const int n = dAuto ? int(min(ceil(Rf * 2.0), 10.0)) : int(ceil(Rf));
            static const int2 dirs[8] = { int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1), int2(1, 1), int2(-1, 1), int2(1, -1), int2(-1, -1) };
            [loop] for (int r = 1; r <= n; r++)
                [unroll] for (int k = 0; k < 8; k++)
                {
                    const float dist = Rf * float(r) / float(n);
                    const float2 nu = uv + float2(dirs[k]) * dist * dt;
                    const int2 nd = clamp(int2(nu * gDepthMap.xy + gDepthMap.zw), int2(0, 0), int2(dw, dh) - 1);
                    const float dn = gDepth.Load(int3(nd, 0));
                    const float nn = (gFlags & 1) != 0 ? dn : 1.0 - dn;
                    if (nn <= nearv) continue;
                    if (contact)
                    {
                        if (nn <= nearC * 1.03) continue;
                        const float2 nu2 = uv + float2(dirs[k]) * dist * 2.0 * dt;
                        const int2 nd2 = clamp(int2(nu2 * gDepthMap.xy + gDepthMap.zw), int2(0, 0), int2(dw, dh) - 1);
                        const float d2 = gDepth.Load(int3(nd2, 0));
                        const float n2 = (gFlags & 1) != 0 ? d2 : 1.0 - d2;
                        if (n2 - nn > 0.5 * (nn - nearC)) continue;
                    }
                    const int2 nm = clamp(int2(nu * gMvMap.xy + gMvMap.zw), int2(0, 0), int2(mw, mh) - 1);
                    const float2 mn = gMv.Load(int3(nm, 0));
                    const bool none = mn.x == gMvInvalid || mn.y == gMvInvalid || any(isnan(mn));
                    if (cam && mn.x > 500.0) { nearv = nn; own = true; stood = mn - 1000.0; continue; }   // t65: the edge of what moves by itself is part of it too
                    if (none) continue;
                    if (dAuto && dist > 1.0 + min(length((mn - m0) * gMvScale * gDepthMap.xy), length(mn * gMvScale * gDepthMap.xy)) * gPerRendered * gDilAhead) continue;
                    nearv = nn; m = mn; own = false;
                }
            if (own) mOk = false;
        }
    }
    if (!mOk && cam) return float4(-stood * gMvScale * gPerRendered, 0.0, nearv);
    if (!mOk) return float4(0.0, 0.0, 0.0, 0.0);   // t64: vectors from the camera: how near what moves by itself is
    // How much the motion kept up (z = 1 + k): this point's motion against its motion one rendered frame before, where it
    // was then; slower now -> k < 1, and a move past the rendered frame is scaled by it (WarpShiftGame). Both under half
    // a pixel: still, k = 1.
    // 1.0.79 (t5): is the motion different a few pixels away (the edge of something)? Marked for the frame's pass (4 on top of z), and what
    // only matters at edges is only done there: asked for each pixel of the frame it was true nearly everywhere in a fast turn.
    bool atEdge = false;
    if (mOk)
    {
        static const int2 eo[8] = { int2(2, 2), int2(-2, 2), int2(2, -2), int2(-2, -2), int2(6, 0), int2(-6, 0), int2(0, 6), int2(0, -6) };
        const float2 mpx = m * gMvScale / gOutTexel;
        const float el = 1.0 + 0.03 * length(mpx);
        [unroll] for (int ei = 0; ei < 8; ei++)
        {
            const float2 mn = gMv.Load(int3(clamp(int2((uv + float2(eo[ei]) * gOutTexel) * gMvMap.xy + gMvMap.zw), int2(0, 0), int2(mw, mh) - 1), 0));
            if (mn.x == gMvInvalid || mn.y == gMvInvalid || length(mn * gMvScale / gOutTexel - mpx) > el) atEdge = true;
        }
    }
    // 1.0.79: vectors finer than the depth (Unreal Engine hands DLSS some at the output size) come widened by the game: a few pixels
    // round something in front hold its vector, but the depth there is the background's. Taken for background they stayed
    // behind as the front moved off -- a line tracing a face. A place with the vector of something nearer right beside it is as near.
    [branch] if (atEdge && (gFlags & 2) != 0 && gMvMap.x > 1.2 * gDepthMap.x)
    {
        static const int2 gd[8] = { int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1), int2(1, 1), int2(-1, 1), int2(1, -1), int2(-1, -1) };
        const float n0 = nearv;
        [loop] for (int gr = 1; gr <= 3; gr++)
            [unroll] for (int gk = 0; gk < 8; gk++)
            {
                const float2 nu = uv + float2(gd[gk]) * float(gr) / gDepthMap.xy;
                const float nn = GNear(nu);
                if (nn <= n0 * 1.03 || nn <= nearv) continue;
                const float2 mn = gMv.Load(int3(clamp(int2(nu * gMvMap.xy + gMvMap.zw), int2(0, 0), int2(mw, mh) - 1), 0));
                if (length((mn - m) * gMvScale / gOutTexel) < 0.25 + 0.03 * length(m * gMvScale / gOutTexel)) nearv = nn;
            }
    }
    // Without frame generation (1.0.79 t4): how the motion is changing, carried on (gPrevOk - 1: FrameWarpGameMotionEaseStrength). The
    // step a frame changes smoothly in a game (21, 26, 31, 37 pixels as a camera gets going): repeating the last one, every moved
    // flash fell short and the next frame jumped, or overshot a stop. The change is added as a vector: compared by speed, as before,
    // the places that hardly move (what a camera moves toward, or turns about) got any factor at all -- an ellipse in the middle of the
    // picture that moved differently. With frame generation: by speed, slower only.
    float k = 1.0;
    float2 more = float2(0.0, 0.0);
    if (gPrevOk > 0.5 && mOk)
    {
        const float2 px = gMvScale * gPerRendered / gOutTexel;     // a vector to pixels, a whole rendered frame
        const float2 cur = m * gMvScale * gPerRendered;
        const int2 pq = clamp(int2((uv + cur) * gMvMap.xy + gMvMap.zw), int2(0, 0), int2(mw, mh) - 1);
        const int2 ps = clamp(int2(uv * gMvMap.xy + gMvMap.zw), int2(0, 0), int2(mw, mh) - 1);
        // The motion the frame before: at this place on the screen (in a steady turn that stays the same, while a point followed is
        // slower toward the middle), where this point was then, and around it (beside something nearer the place looked up may
        // be the near thing's): the one most like this point's.
        float2 mp = m;
        float dm = 1e9;
        [loop] for (int er = -1; er <= (mw > 1.2 * gDepthMap.x ? 2 : 1); er++)      // 2: past a rim the game widened (above)
        {
            if (er == 1 && (!atEdge || dm <= 0.05 * length(m * px))) break;   // steady enough, or nothing else near
            [unroll] for (int ey = -1; ey <= 1; ey++)
                [unroll] for (int ex = -1; ex <= 1; ex++)
                {
                    if (er <= 0 && (ex != 0 || ey != 0)) continue;
                    const float2 me = gMvPrev.Load(int3(clamp((er < 0 ? ps : pq) + int2(ex, ey) * max(er, 0) * max(2, int(mw / 640u)), int2(0, 0), int2(mw, mh) - 1), 0));
                    if (me.x == gMvInvalid || me.y == gMvInvalid || any(isnan(me)) || (cam && me.x > 500.0)) continue;
                    const float de = length((me - m) * px);
                    if (de < dm) { dm = de; mp = me; }
                }
        }
        const float a = length(m * px), b = length(mp * px);
        if (dm < 1e8 && gPerRendered > 1.01) { if (a > 0.5 && b > 0.5) { k = saturate(a / (0.8 * b)); k *= k; } }
        else if (dm < 1e8 && gPrevOk > 1.001 && a > 0.05)
        {
            const float2 d = m - mp;
            const float w = smoothstep(0.05, 0.15, dm / max(a, b));   // a steady camera's steps wobble by a few percent with the frame times
            const float along = dot(m * px, d * px) / max(a * dm, 1e-6);   // 1 faster .. -1 slower
            // On 11 captures from Oblivion Remastered and Hellraiser 0.75 of the change was best (picture error 10.4 -> 9.9 of 255), 2 and
            // 3 times it worse than none: strength 1 is 0.75, and higher ones end at 1
            const float st = min(0.75 * (gPrevOk - 1.0), 1.0);
            // slowing down, no further than a stop in the direction that slows (a camera going from sideways to up: sideways stops, it
            // doesn't turn back); else no more than a third on top
            const float lim = max(-along, 0.33) * a / max(dm, 1e-6);
            more = d * w * min(st, lim);
        }
    }
    // 1.0.79 (gFlags & 8388608): a moved frame carries on where this point is heading, and there the motion differs a little:
    // in a turn by the perspective, on a road as it gets nearer. Going straight on at the last step missed by up to 10% of the
    // move. The vectors there say how things move there, so they are taken (0.8 of a frame on: moves are 0.4-0.8 of one), where
    // it is the same surface: a similar vector and distance. Not with interpolation: there the motion is known.
    if ((gFlags & 8388608u) != 0 && (gFlags & 2) != 0)
    {
        const float2 to = uv - m * gMvScale * gPerRendered * 0.8;
        if (all(to > 0.0) && all(to < 1.0))
        {
            uint tw, th; gDepth.GetDimensions(tw, th);
            const float2 mt = gMv.Load(int3(clamp(int2(to * gMvMap.xy + gMvMap.zw), int2(0, 0), int2(mw, mh) - 1), 0));
            const float dt = gDepth.Load(int3(clamp(int2(to * gDepthMap.xy + gDepthMap.zw), int2(0, 0), int2(tw, th) - 1), 0));
            const float nt = (gFlags & 1) != 0 ? dt : 1.0 - dt;
            if (mt.x != gMvInvalid && mt.y != gMvInvalid && !any(isnan(mt)) && !(cam && mt.x > 500.0) &&
                length((mt - m) * gMvScale / gOutTexel) < 0.3 * length(m * gMvScale / gOutTexel) && abs(nt - nearv) < 0.25 * max(nt, nearv)) m = mt;
        }
    }
    m += more;
    // Streamline: the pixel was at uv + m * mvecScale in the frame before, so it moved by the opposite.
    float2 stp = m * gMvScale;
    [branch] if (lens) stp += bend - LensMv(uv - bend + stp);         // and the step as it shows after the lens
    return float4(-stp, 1.0 + k + (atEdge ? 4.0 : 0.0), saturate(nearv));
}

// HUD mask (where the game hands its upscaler a HUD-less picture of the frame, e.g. 007 First Light): what differs
// between the finished frame and the HUD-less picture is HUD. Nine taps over each texel's footprint. Only what
// differed at this Present and the one before counts (raw AND previous raw): with frame generation every other shown
// frame is generated, and a generated frame differs from the rendered frame's HUD-less picture wherever things move
// -- the rendered frame next to it doesn't, so the AND keeps only the HUD.
//
// 1.0.80 t21: the same pixel in both. The points looked at lie exactly between two pixels here and there (the middle one of 3x3 or 5x5 over
// a mask texel of two pixels), and the place was worked out twice, once with each picture's size: where the driver rounded one of them down
// and the other up, a whole row was compared with the row beside it -- two pictures without any difference were HUD in lines, wherever the
// scene is bright and detailed (Hellraiser: walls held still in streaks). So: found once where both are the same size, and clear of the edge.
bool HudSame(uint fw, uint fh) { return gHMap.x == float(fw) && gHMap.y == float(fh) && gHMap.z == 0.0 && gHMap.w == 0.0; }
int2 HudFinalAt(float2 u, uint fw, uint fh) { return clamp(int2(floor(u * float2(fw, fh) + 0.25)), int2(0, 0), int2(fw, fh) - 1); }
int2 HudLessAt(float2 u, int2 fq, uint fw, uint fh, uint lw, uint lh)
{
    if (HudSame(fw, fh)) return min(fq, int2(lw, lh) - 1);
    return clamp(int2(floor(u * gHMap.xy + gHMap.zw + 0.25 * gHMap.xy / float2(fw, fh))), int2(0, 0), int2(lw, lh) - 1);
}
struct HudOut { float raw : SV_Target0; float hud : SV_Target1; };
// gHudMode 3 (1.0.47): against DLSS's output -- the scene before post-processing and the HUD -- by structure, not value:
// tone mapping, grading, bloom and vignette change the values but keep the scene's local structure (a monotone change);
// the HUD adds structure the scene doesn't have. Over a 6x6 window of the frame around the texel: the frame's
// brightness (its code values; log for a linear frame) against the scene's (log) -- where the frame has structure and
// either the scene is flat there or the two don't go together (correlation under 0.4), it is HUD.
float HudLumF(float3 a) { float y = dot(a, float3(0.2126, 0.7152, 0.0722)); return (gFlags & 8) != 0 ? log2(max(y, 1e-4)) * 0.125 : y; }
float HudLumS(float3 b) { return log2(max(dot(max(b, 0.0), float3(0.2126, 0.7152, 0.0722)), 1e-4)) * 0.125; }
float HudByStructure(float2 uv, uint fw, uint fh, uint lw, uint lh)
{
    float sf = 0.0, ss = 0.0, sff = 0.0, sss = 0.0, sfs = 0.0;
    const float2 fpx = 1.0 / float2(fw, fh);
    [unroll] for (int y = 0; y < 6; y++)
        [unroll] for (int x = 0; x < 6; x++)
        {
            float2 fu = uv + (float2(x, y) - 2.5) * fpx;
            int2 fq = HudFinalAt(fu, fw, fh);
            int2 lq = HudLessAt(fu, fq, fw, fh, lw, lh);
            float f = HudLumF(hFinal.Load(int3(fq, 0)).rgb), l = HudLumS(hLess.Load(int3(lq, 0)).rgb);
            sf += f; ss += l; sff += f * f; sss += l * l; sfs += f * l;
        }
    const float n = 36.0;
    const float mf = sf / n, ms = ss / n;
    const float vf = max(sff / n - mf * mf, 0.0), vs = max(sss / n - ms * ms, 0.0), cv = sfs / n - mf * ms;
    const float df = sqrt(vf), ds = sqrt(vs);
    if (df < 0.015) return 0.0;                          // nothing to see in the frame here
    if (ds < 0.01) return 1.0;                           // structure in the frame over a flat scene
    return cv / (df * ds) < 0.4 ? 1.0 : 0.0;             // structure that doesn't follow the scene's
}

float WLin(float3 v)     // brightness of a coded colour (gFlags: 8 linear, 134217728 HDR10, else gamma)
{
    v = max(v, 0.0);
    if ((gFlags & 134217728u) != 0)
    {
        const float3 q = pow(saturate(v), 1.0 / 78.84375);
        v = pow(max(q - 0.8359375, 0.0) / (18.8515625 - 18.6875 * q), 1.0 / 0.1593017578125) * 125.0;
    }
    else if ((gFlags & 8) == 0) v = pow(v, 2.2);
    return dot(v, float3(0.25, 0.65, 0.1));
}
// 1.0.79 t9: the frame against its HUD-less picture (hFinal, hLess): is there a dark rim over the whole screen (darker in at least
// two corners, not in more than one of the others), and is this place only the scene made darker by it? < 0 no, else the light it
// lets through. tol: how far the points around may be from one another. (Oblivion, sneaking, HDR10: the mask took the rim for HUD
// where the scene is bright -- the sky stood still outside an ellipse, dark ground didn't.)
float RimLight(float2 uv, float tol)
{
    uint fw, fh, lw, lh;
    hFinal.GetDimensions(fw, fh);
    hLess.GetDimensions(lw, lh);
    static const float2 o[9] = { float2(-1, 0), float2(1, 0), float2(0, -1), float2(0, 1), float2(-1, -1), float2(1, 1), float2(1, -1), float2(-1, 1), float2(0, 0) };
    int dark = 0, not_ = 0;
    [unroll] for (int i = 0; i < 4; i++)
    {
        const float2 cu = float2((i & 1) != 0 ? 0.985 : 0.015, (i & 2) != 0 ? 0.985 : 0.015);
        float a = 0.0, b = 0.0;
        [unroll] for (int j = 4; j < 9; j++)
        {
            const float2 cj = cu + o[j] * 3.0 / float2(fw, fh);
            const int2 cq = HudFinalAt(cj, fw, fh);
            a += WLin(hFinal.Load(int3(cq, 0)).rgb);
            b += WLin(hLess.Load(int3(HudLessAt(cj, cq, fw, fh, lw, lh), 0)).rgb);
        }
        if (b < 5.0 * 0.0005) continue;                   // black: tells nothing
        if (a < 0.985 * b) dark++; else not_++;
    }
    if (dark < 2 || not_ > 1) return -1.0;
    float x[9], y[9], xs = 0.0, ys = 0.0;
    [unroll] for (int n = 0; n < 9; n++)
    {
        const float2 u = uv + o[n] * (n < 4 ? 2.0 : 5.0) / float2(fw, fh);
        const int2 uq = HudFinalAt(u, fw, fh);
        x[n] = WLin(hLess.Load(int3(HudLessAt(u, uq, fw, fh, lw, lh), 0)).rgb);
        y[n] = WLin(hFinal.Load(int3(uq, 0)).rgb);
        xs += x[n]; ys += y[n];
    }
    if (xs < 9.0 * 0.0005) return ys < 9.0 * 0.0005 ? 1.0 : -1.0;
    const float r = ys / xs;
    if (r > 1.05) return -1.0;
    [unroll] for (int m = 0; m < 9; m++) if (abs(y[m] - r * x[m]) > tol * r * x[m] + 0.02 * r * xs / 9.0 + 0.002) return -1.0;
    return max(r, 0.02);
}
HudOut PSWarpHud(float4 pos : SV_Position)
{
    float2 uv = pos.xy * gOutTexel;
    uint fw, fh, lw, lh;
    hFinal.GetDimensions(fw, fh);
    hLess.GetDimensions(lw, lh);
    if (gHudMode == 3)
    {
        HudOut s;
        s.raw = HudByStructure(uv, fw, fh, lw, lh);
        s.hud = (s.raw > 0.5 && hPrev.Load(int3(int2(pos.xy), 0)) > 0.5) ? 1.0 : 0.0;
        return s;
    }
    if (gHudMode == 4)
    {
        // t17: the HUD capture's pair (the same encoding), grown: the largest difference over this mask texel and the ones
        // beside it (5x5 samples over 3 texels), at half the threshold -- the HUD's soft glow and coloured fringe (Hellraiser's
        // numbers) fell outside the mask, moved with the scene, and the soften fill's smear drew them out into streaks
        float d4 = 0.0;
        [unroll] for (int y = 0; y < 5; y++)
            [unroll] for (int x = 0; x < 5; x++)
            {
                float2 fu = uv + ((float2(x, y) + 0.5) / 5.0 - 0.5) * 3.0 * gOutTexel;
                int2 fq = HudFinalAt(fu, fw, fh);
                int2 lq = HudLessAt(fu, fq, fw, fh, lw, lh);
                const float3 e4 = abs(hFinal.Load(int3(fq, 0)).rgb - hLess.Load(int3(lq, 0)).rgb);
                d4 = max(d4, max(max(e4.r, e4.g), e4.b));
            }
        HudOut o4;
        o4.raw = d4 > gHudThr * 0.5 ? 1.0 : 0.0;
        // t31: && works out both its sides in HLSL, so the rim was measured at every texel: 0.53 of the pass's 0.54 ms (RTX 5080, 4K)
        [branch] if (o4.raw > 0.5) { if (RimLight(uv, 0.4) >= 0.0) o4.raw = 0.0; }
        o4.hud = (o4.raw > 0.5 && hPrev.Load(int3(int2(pos.xy), 0)) > 0.5) ? 1.0 : 0.0;
        return o4;
    }
    float d = 0.0;
    [unroll] for (int y = 0; y < 3; y++)
    {
        [unroll] for (int x = 0; x < 3; x++)
        {
            float2 fu = uv + ((float2(x, y) + 0.5) / 3.0 - 0.5) * gOutTexel;
            int2 fq = HudFinalAt(fu, fw, fh);
            int2 lq = HudLessAt(fu, fq, fw, fh, lw, lh);
            float3 a = hFinal.Load(int3(fq, 0)).rgb, b = hLess.Load(int3(lq, 0)).rgb;
            bool rel = (gFlags & 8) != 0;
            if (gHudMode == 1)
            {
                // PQ -> nits -> scRGB (80-nit units), BT.2020 -> BT.709
                float3 p = pow(saturate(a), 1.0 / 78.84375);
                float3 n = pow(max(p - 0.8359375, 0.0) / (18.8515625 - 18.6875 * p), 1.0 / 0.1593017578125) * (10000.0 / 80.0);
                a = float3(dot(n, float3(1.6605, -0.5876, -0.0728)), dot(n, float3(-0.1246, 1.1329, -0.0083)), dot(n, float3(-0.0182, -0.1006, 1.1187)));
                rel = true;
            }
            else if (gHudMode == 2)
            {
                a = saturate(a);
                a = lerp(a / 12.92, pow((a + 0.055) / 1.055, 2.4), step(0.04045, a));
                rel = true;
            }
            float3 e = abs(a - b);
            float m = max(max(e.r, e.g), e.b);
            if (rel) m /= 0.2 + max(max(max(abs(a.r), abs(a.g)), abs(a.b)), max(max(abs(b.r), abs(b.g)), abs(b.b)));   // linear: relative
            d = max(d, m);
        }
    }
    HudOut o;
    o.raw = d > gHudThr ? 1.0 : 0.0;
    [branch] if (o.raw > 0.5 && gHudMode == 0) { if (RimLight(uv, 0.4) >= 0.0) o.raw = 0.0; }
    o.hud = (o.raw > 0.5 && hPrev.Load(int3(int2(pos.xy), 0)) > 0.5) ? 1.0 : 0.0;
    return o;
}

// 1.0.79 t7: a wash over the whole screen that the game draws with its HUD -- the dark rim while sneaking (Oblivion), a red one
// when hurt. Held like the rest of the HUD, everything under it stood still and only the clear ellipse in the middle was moved.
// Its transparency is there at the screen's corners and changes slowly from pixel to pixel; text, icons and panels do neither.
// 1.0.80 t70: the game's own HUD texture (kinds 4, 5) with its alpha the other way round -- 1 where the scene is left as it is (the
// texture cleared to that, DX11): gHMap.x below 0, which nothing else sets
// -1 that, -2 cleared to a colour (its brightness then says nothing), -3 both
float4 UiTex(int2 q)
{
    float4 u = hLess.Load(int3(q, 0));
    if (gHMap.x < -1.5) u.rgb = 0.0;
    if ((gHMap.x < 0.0 && gHMap.x > -1.5) || gHMap.x < -2.5) u.a = 1.0 - u.a;
    return u;
}
// 1.1.0 t83: solid black in the HUD texture where the frame isn't black: a shape the game uses for something else (The Last of Us Part I,
// aiming: a black box and disc in the middle of the screen, which held the scene under them still). at: a texel of it, sc: there on the screen
bool HudUnshown(int2 at, float2 sc)
{
    uint w, h, uw, uh;
    hLess.GetDimensions(w, h); hUi.GetDimensions(uw, uh);
    [loop] for (int i = 0; i < 9; i++)
    {
        const int2 o = int2(i % 3 - 1, i / 3 - 1) * 5;
        const float4 u = UiTex(clamp(at + o, int2(0, 0), int2(w, h) - 1));
        [branch] if (u.a > 0.97 && max(max(u.r, u.g), u.b) < 0.006)
        {
            const float3 s = hUi.Load(int3(clamp(int2(sc * float2(uw, uh)) + o, int2(0, 0), int2(uw, uh) - 1), 0)).rgb;
            if (max(max(s.r, s.g), s.b) > 0.3) return true;
        }
    }
    return false;
}
float WashAlphaA(int2 q, bool colour)
{
    uint w, h;
    if (colour) hLess.GetDimensions(w, h); else hFinal.GetDimensions(w, h);
    q = clamp(q, int2(0, 0), int2(w, h) - 1);
    if (!colour) return hFinal.Load(int3(q, 0)).a;
    const float4 u = UiTex(q);
    return max(u.a, max(max(u.r, u.g), u.b));
}
float WashAlpha(float2 uv, float2 off, int kind)
{
    uint w, h, w2, h2;
    hFinal.GetDimensions(w, h);
    if (kind == 6)
    {
        hPrev.GetDimensions(w2, h2);
        return saturate(max(WashAlphaA(int2(uv * float2(w, h) + off), false), hPrev.Load(int3(clamp(int2(uv * float2(w2, h2) + off), int2(0, 0), int2(w2, h2) - 1), 0))));
    }
    hLess.GetDimensions(w2, h2);
    float a = WashAlphaA(int2(uv * float2(w2, h2) + off), true);
    if (kind == 5)
    {
        const float4 u = hFinal.Load(int3(clamp(int2(uv * float2(w, h) + off), int2(0, 0), int2(w, h) - 1), 0));
        a = max(a, max(u.a, max(max(u.r, u.g), u.b)));
    }
    return saturate(a);
}
// 1.1.0 t76: a faint wide glow around HUD (kinds 4, 5: Assassin's Creed Unity's map while enemies are near), up to 6 %, changing by
// next to nothing from pixel to pixel: held, a large part of the scene round the map stood still, and came and went with the glow. It moves
// with the scene instead, where nobody sees it move. The soft edge of text or an icon has something solid, or a steeper step, close by.
bool HudGlow(float2 uv, float a, int kind, float h)
{
    if (a > 0.06) return false;
    static const float2 o[8] = { float2(-1, 0), float2(1, 0), float2(0, -1), float2(0, 1), float2(-1, -1), float2(1, 1), float2(1, -1), float2(-1, 1) };
    const float k = max(h / 2160.0, 0.5);
    bool r = true;
    [loop] for (int i = 0; i < 8 && r; i++)
        if (abs(WashAlpha(uv, o[i] * 3.0 * k, kind) - a) > 0.018 || abs(WashAlpha(uv, o[i] * 10.0 * k, kind) - a) > 0.06) r = false;
    return r;
}
// 1 where nothing is taken from the light, 0 all of it; below 0: no such rim here. The scene moves under it, and is made as dark
// as this place is (t8: in linear light, as strong as the game made it -- its scene copy against its frame, kind 6; t7 divided
// the coded values, which is right for SDR only: in HDR10 the moved flashes had another brightness toward the edges).
float HudWash(float2 uv, float a, int kind, float2 us)       // us: the same place in the frame shown (after a lens)
{
    float cmin = 1.0, cmax = 0.0;
    [unroll] for (int i = 0; i < 4; i++)
    {
        const float ca = WashAlpha(float2((i & 1) != 0 ? 0.985 : 0.015, (i & 2) != 0 ? 0.985 : 0.015), float2(0.0, 0.0), kind);
        cmin = min(cmin, ca); cmax = max(cmax, ca);
    }
    if (cmin < 0.004 || a > cmax + 0.05) return -1.0;     // no rim, or a panel on top of it
    static const float2 o[9] = { float2(-1, 0), float2(1, 0), float2(0, -1), float2(0, 1), float2(-1, -1), float2(1, 1), float2(1, -1), float2(-1, 1), float2(0, 0) };
    // a soft step of 1 % for each pixel is more than such a rim has, less than the softest shadow of text
    bool smooth_ = a <= 0.98;
    [unroll] for (int j = 0; j < 8; j++)
        if (abs(WashAlpha(uv, o[j] * 3.0, kind) - a) > 0.06 || abs(WashAlpha(uv, o[j] * 10.0, kind) - a) > 0.15) smooth_ = false;
    const float model = (gFlags & (8u | 134217728u)) != 0 ? 1.0 - a : pow(saturate(1.0 - a), 2.2);
    if (kind != 6) return smooth_ ? max(model, 0.02) : -1.0;
    // the frame (before ReShade's effects where given) against the scene right before the HUD went over it
    const bool pre = (gFlags & 67108864u) != 0;
    uint lw, lh, uw, uh;
    hLess.GetDimensions(lw, lh);
    if (pre) gMv.GetDimensions(uw, uh); else hUi.GetDimensions(uw, uh);
    const float2 su = uv;
    float3 ss = 0.0, hs = 0.0;
    float x[9], y[9];
    [unroll] for (int n = 0; n < 9; n++)
    {
        const float2 d = o[n] * (n < 4 ? 2.0 : 5.0);
        const float3 h = hLess.Load(int3(clamp(int2(su * float2(lw, lh) + d), int2(0, 0), int2(lw, lh) - 1), 0)).rgb;
        const int3 uq = int3(clamp(int2((pre ? su : us) * float2(uw, uh) + d), int2(0, 0), int2(uw, uh) - 1), 0);
        float3 v;
        if (pre) v = float3(gMv.Load(uq), gDepth.Load(uq)); else v = hUi.Load(uq).rgb;
        x[n] = WLin(h); y[n] = WLin(v);
        hs.x += x[n]; ss.x += y[n];
    }
    if (hs.x < 9.0 * 0.0005) return smooth_ || ss.x < 9.0 * 0.0005 ? max(model, 0.02) : -1.0;   // (almost) black: can't be measured, hardly seen
    const float r = ss.x / hs.x;
    // text and icons aren't the scene made darker: each point has to fit (a fifth off, more where it is dark)
    bool fits = r <= 1.05;
    [unroll] for (int m = 0; m < 9; m++) if (abs(y[m] - r * x[m]) > 0.2 * r * x[m] + 0.02 * r * hs.x / 9.0 + 0.002) fits = false;
    if (!smooth_ && !fits) return -1.0;
    return clamp(r, 0.02, 2.0);
}
// For the presenter (dx/bfi_presenter.cpp, UnderWash): red -1 = such a rim, alpha = the light it takes.
float4 WashLayer(float k) { return float4(-1.0, 0.0, 0.0, 1.0 - k); }

// The HUD layer (1.0.59 test), at the frame's size: the HUD's colour (premultiplied by its transparency) and its
// transparency, in the frame's encoding, so the presenter can move the scene under it and lay the HUD back on top where
// it was: shown = HUD + (1 - a) x scene (Streamline's own definition of the two buffers). From the game's HUD colour and
// transparency as they are (1); from its transparency alone and the HUD-less picture (2): HUD = frame - (1 - a) x HUD-less;
// from the HUD-less picture alone (0): the transparency estimated from how much the frame differs from it -- a small
// difference is scene (nothing kept), a large one solid HUD.
// the finished picture (t8), the game's frame with its HUD (t9) and the one from before ReShade's effects (t12) at half size, brightness only
float4 PSWarpLensLook(float4 pos : SV_Position) : SV_Target
{
    const int2 q = int2(pos.xy) * 2;
    float3 r = float3(0.0, 0.0, 0.0);
    [unroll] for (int k = 0; k < 4; k++)
    {
        const int3 p = int3(q + int2(k & 1, k >> 1), 0);
        const float3 w = float3(0.25, 0.6, 0.15);
        r += float3(dot(max(hFinal.Load(p).rgb, 0.0), w), dot(max(hLess.Load(p).rgb, 0.0), w), dot(max(hUi.Load(p).rgb, 0.0), w)) * 0.25;
    }
    if ((gFlags & 8) != 0) r = r / (1.0 + r);
    return float4(saturate(r), 1.0);
}
// a frame from before the lens (t8), bent as the finished picture is
float4 PSWarpLensBend(float4 pos : SV_Position) : SV_Target
{
    uint w, h;
    hFinal.GetDimensions(w, h);
    const float2 size = float2(w, h), t = clamp(pos.xy + LensAt(pos.xy / size) * size - 0.5, 0.0, size - 1.001);
    const int2 i = int2(t);
    const float2 f = t - float2(i);
    return lerp(lerp(hFinal.Load(int3(i, 0)), hFinal.Load(int3(i + int2(1, 0), 0)), f.x), lerp(hFinal.Load(int3(i + int2(0, 1), 0)), hFinal.Load(int3(i + int2(1, 1), 0)), f.x), f.y);
}
// 1.0.80 t54: a HUD neither the game nor the HUD capture gives, found from the picture (dx/bfi_stillhud.h; as vulkan/shaders/stillhud.comp,
// where it is explained). t8 this frame, t9 the one before, t10 the counts, t12 this frame's motion. PSWarpStill0 counts how often a place
// looked like HUD (up 2, down 1, HUD from 5), PSWarpStill1 marks those in the motion: w = -2.
float3 StillAt(Texture2D<float4> t, float2 uv, float2 size)
{
    [branch] if ((gFlags & 536870912u) != 0) uv += LensAt(uv);          // t55: these frames are from before the lens, the motion is where it is after it
    const float2 p = clamp(uv * size - 0.5, 0.0, size - 1.001);
    const int2 i = int2(p);
    const float2 f = p - float2(i);
    const float3 c = max(lerp(lerp(t.Load(int3(i, 0)).rgb, t.Load(int3(i + int2(1, 0), 0)).rgb, f.x), lerp(t.Load(int3(i + int2(0, 1), 0)).rgb, t.Load(int3(i + int2(1, 1), 0)).rgb, f.x), f.y), 0.0);
    return (gFlags & 8) != 0 ? sqrt(c / (1.0 + c)) : c;
}
bool StillSame(float2 uv, float2 own, int2 s, float2 size)
{
    const float4 o = hUi.Load(int3(clamp(int2(uv * float2(s)), int2(0, 0), s - 1), 0));
    return o.z >= 0.5 && length(o.xy * size - own) <= 0.25 * length(own) + 2.0;
}
float4 PSWarpStill0(float4 pos : SV_Position) : SV_Target
{
    const int2 q = int2(pos.xy);
    uint fw, fh, mw, mh;
    hFinal.GetDimensions(fw, fh); hUi.GetDimensions(mw, mh);
    const float2 size = float2(fw, fh);
    const int2 s = int2(mw, mh);
    const float4 g = hUi.Load(int3(q, 0));
    float n = gHudMode != 0 ? 0.0 : floor(hPrev.Load(int3(q, 0)) * 255.0 + 0.5);
    const bool was = n >= 5.0;
    const float2 uv = pos.xy * gOutTexel, a = uv - g.xy, b = uv + g.xy, own = g.xy * size;
    [branch] if (g.w >= -0.5 && g.z >= 0.5 && length(own) >= 2.0 && all(min(a, b) >= 0.0) && all(max(a, b) <= 1.0) && StillSame(a, own, s, size) && StillSame(b, own, s, size))
    {
        const float3 i1 = StillAt(hFinal, uv, size), i0 = StillAt(hLess, uv, size), s1 = StillAt(hLess, a, size), s0 = StillAt(hFinal, b, size);
        const float3 e1 = i1 - s1, e0 = i0 - s0, seen = i1 - i0, scene = s1 - s0;
        const float n1 = length(e1), n0 = length(e0), least = min(n1, n0);
        const float k = clamp(dot(seen, scene) / max(dot(scene, scene), 1e-6), 0.0, 0.8);
        const bool hud = least >= (was ? 0.05 : 0.1) && dot(e1, e0) >= 0.75 * n1 * n0 && length(seen - k * scene) <= (was ? 0.4 : 0.25) * least;
        n = hud ? min(n + 2.0, 12.0) : max(n - 1.0, 0.0);
    }
    return float4(n / 255.0, 0.0, 0.0, 1.0);
}
float4 PSWarpStill1(float4 pos : SV_Position) : SV_Target
{
    static const int2 o[12] = { int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1), int2(1, 1), int2(-1, 1), int2(1, -1), int2(-1, -1), int2(2, 0), int2(-2, 0), int2(0, 2), int2(0, -2) };
    const int2 q = int2(pos.xy);
    uint w, h;
    hPrev.GetDimensions(w, h);
    if (hPrev.Load(int3(q, 0)) < 4.5 / 255.0)
    {
        int n = 0;
        [unroll] for (int i = 0; i < 12; i++) if (hPrev.Load(int3(clamp(q + o[i], int2(0, 0), int2(w, h) - 1), 0)) >= 4.5 / 255.0) n++;
        if (n < 2) discard;
    }
    return float4(0.0, 0.0, 0.0, -2.0);
}
// 1.1.0 t88: what rides on the weapon -- a hologram beside it (Callisto's ammunition ring) has no depth and no motion of its own, the game's
// vectors there are the wall's behind it, and it was torn apart. The nearest thing within 64 px (of 2160) gives the motion it may have;
// where the picture fits that and not the wall's, counted along that motion, it gets it. gHudThr: how near a weapon is at least.
// PSWarpRide0: t8 this frame, t9 the one before, t10 the count before, t12 the motion. xy the near thing's motion, z the count, w its nearness.
float4 PSWarpRide0(float4 pos : SV_Position) : SV_Target
{
    static const float2 dir[8] = { float2(1.0, 0.0), float2(0.92388, 0.38268), float2(0.70711, 0.70711), float2(0.38268, 0.92388), float2(0.0, 1.0), float2(-0.38268, 0.92388), float2(-0.70711, 0.70711), float2(-0.92388, 0.38268) };
    const int2 q = int2(pos.xy);
    uint fw, fh, mw, mh;
    hFinal.GetDimensions(fw, fh); hUi.GetDimensions(mw, mh);
    const float2 size = float2(fw, fh);
    const int2 s = int2(mw, mh);
    const float4 g = hUi.Load(int3(q, 0));
    if (g.w >= gHudThr) return float4(0.0, 0.0, 0.0, 0.0);              // the weapon itself: its own motion is right
    float4 near = float4(0.0, 0.0, 0.0, 0.0);
    // (gHudMode & 2: the HUD texture's elements too, which reach further out: Dead Space's, 118 px)
    [loop] for (int r = 1; r <= ((gHudMode & 2) != 0 ? 8 : 4); r++)
        [loop] for (int k = 0; k < 16; k++)
        {
            const float2 o = dir[(uint)k & 7u] * (k < 8 ? 1.0 : -1.0) * (float)r * (16.0 / 2160.0) * (float)mh;
            const float4 t = hUi.Load(int3(clamp(q + int2(round(o)), int2(0, 0), s - 1), 0));
            if (t.z > 0.5 && t.w > near.w) near = t;
        }
    if (near.w < gHudThr || near.w < 1.5 * g.w) return float4(0.0, 0.0, 0.0, 0.0);
    const float4 none = float4(near.xy, 0.0, near.w);
    const float2 uv = pos.xy * gOutTexel, was0 = uv - near.xy;
    if (g.w < -0.5 || g.z < 0.5 || any(was0 < 0.0) || any(was0 > 1.0)) return none;
    float n = (gHudMode & 1) != 0 ? 0.0 : clamp(hPrev.Load(int3(clamp(int2(was0 * float2(s)), int2(0, 0), s - 1), 0)), 0.0, 12.0);
    const bool was = n >= 3.0;
    bool hud = false;
    // (not where the weapon was in front a frame ago: what it uncovers has nothing to compare with)
    bool bare = false;
    [loop] for (int b = 0; b < 5; b++) bare = bare || hUi.Load(int3(clamp(int2((uv - g.xy) * float2(s)) + (b == 0 ? int2(0, 0) : int2(round(dir[((uint)b * 2u) & 7u] * ((uint)b > 2u ? -2.0 : 2.0)))), int2(0, 0), s - 1), 0)).w >= gHudThr;
    [branch] if (!bare && length((g.xy - near.xy) * size) >= 2.0)
    {
        const float3 i1 = StillAt(hFinal, uv, size), s1 = StillAt(hLess, uv - g.xy, size), e1 = i1 - s1;
        const float n1 = length(e1);
        [branch] if (n1 >= (was ? 0.05 : 0.1))
        {
            static const float2 j[5] = { float2(0.0, 0.0), float2(1.5, 0.0), float2(-1.5, 0.0), float2(0.0, 1.5), float2(0.0, -1.5) };
            [loop] for (int i = 0; i < 5 && !hud; i++)
            {
                const float2 u0 = was0 - j[i] / size;
                const float3 i0 = StillAt(hLess, u0, size), s0 = StillAt(hFinal, u0 + g.xy, size), e0 = i0 - s0, seen = i1 - i0, scene = s1 - s0;
                const float n0 = length(e0), least = min(n1, n0), m = clamp(dot(seen, scene) / max(dot(scene, scene), 1e-6), 0.0, 0.8);
                hud = least >= (was ? 0.05 : 0.1) && ((dot(e1, e0) >= 0.75 * n1 * n0 && length(seen - m * scene) <= (was ? 0.5 : 0.3) * least) || length(seen) <= 0.15 * least);
            }
        }
    }
    return float4(near.xy, hud ? min(n + 2.0, 12.0) : max(n - 1.0, 0.0), near.w);
}
// a HUD texture's element on the weapon (Dead Space's ammunition): in the middle of the screen, subtitles and the like stay held
bool RideZone(float2 uv) { return all(uv > float2(0.1, 0.1)) && all(uv < float2(0.9, 0.8)); }
// t9 what PSWarpRide0 found, t8 the game's HUD texture (gHudMode 1): written into the motion, holes between its strokes too
float4 PSWarpRide1(float4 pos : SV_Position) : SV_Target
{
    static const int2 o[8] = { int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1), int2(1, 1), int2(-1, 1), int2(1, -1), int2(-1, -1) };
    const int2 q = int2(pos.xy);
    const float4 r = hLess.Load(int3(q, 0));
    if (r.w <= 0.0) discard;
    uint w, h;
    hLess.GetDimensions(w, h);
    const int2 s = int2(w, h);
    bool on = false;
    const float2 uv = pos.xy * gOutTexel;
    [branch] if (gHudMode != 0 && RideZone(uv))
    {
        uint tw, th;
        hFinal.GetDimensions(tw, th);
        float2 ut = uv;
        [branch] if ((gFlags & 536870912u) != 0) ut += LensAt(uv);
        [loop] for (int i = -1; i < 16 && !on; i++)
            on = hFinal.Load(int3(clamp(int2(ut * float2(tw, th)) + (i < 0 ? int2(0, 0) : o[(uint)i & 7u] * (i < 8 ? 2 : 4)), int2(0, 0), int2(tw, th) - 1), 0)).a > 0.004;
    }
    [branch] if (!on)
    {
        int c = 0;
        [loop] for (int k = 0; k < 24; k++)
        {
            const float d = (k < 8 ? 6.0 : k < 16 ? 12.0 : 20.0) * (((uint)k & 4u) != 0 ? 0.70711 : 1.0) * (float)h / 2160.0;
            if (hLess.Load(int3(clamp(q + int2(round(float2(o[(uint)k & 7u]) * d)), int2(0, 0), s - 1), 0)).z >= 3.0) c++;
        }
        on = c >= 4 || (c >= 2 && r.z >= 3.0);
    }
    if (!on) discard;
    return float4(r.xy, 1.0, r.w);
}
float4 HudLayerOf(float4 pos, int kind)
{
    uint fw, fh;
    hFinal.GetDimensions(fw, fh);
    int2 q = int2(pos.xy);
    // (t46: the finished picture is bent by a lens after the game's HUD was drawn: ug this place before it, for all but the frame shown)
    const float2 us = pos.xy / float2(fw, fh);
    float2 ug = us;
    [branch] if ((gFlags & 536870912u) != 0) { ug = saturate(us + LensAt(us)); q = clamp(int2(ug * float2(fw, fh)), int2(0, 0), int2(fw, fh) - 1); }
    const float2 uv = kind >= 3 ? us : ug;                   // (0 to 2: the frame, too, is the one from before the lens)
    const float3 f = hFinal.Load(int3(q, 0)).rgb;
    if (kind == 6)
    {
        // 1.0.60 t20: the game's HUD textures' alpha (t8, and t10 read as the alpha of the second, or the first again), its
        // scene copied right before it blends them over it (t9, the frame's encoding) and the frame shown (t12): the HUD as
        // it was blended, frame - (1 - a) x scene -- as the game's own HUD colour and transparency (kind 1)
        uint lw, lh, uw, uh, pw, ph;
        hLess.GetDimensions(lw, lh);
        hUi.GetDimensions(uw, uh);
        hPrev.GetDimensions(pw, ph);
        // 1.0.66 t10: the HUD textures where the game bends them onto the screen (FrameWarpHudCurve, scale, move) -- the scene
        // copy and the frame shown are the screen's own
        const float2 ub = HudBend(ug);
        const int2 qb = clamp(int2(ub * float2(fw, fh)), int2(0, 0), int2(fw, fh) - 1);
        float ua = hFinal.Load(int3(qb, 0)).a;
        ua = saturate(max(ua, hPrev.Load(int3(clamp(int2(ub * float2(pw, ph)), int2(0, 0), int2(pw, ph) - 1), 0))));
        const float3 shown = hUi.Load(int3(clamp(int2(uv * float2(uw, uh)), int2(0, 0), int2(uw, uh) - 1), 0)).rgb;
        const float3 h = hLess.Load(int3(clamp(int2(ug * float2(lw, lh)), int2(0, 0), int2(lw, lh) - 1), 0)).rgb;
        const float3 hud = max(shown - (1.0 - ua) * h, 0.0);
        // t23: HUD drawn added on with no alpha of its own (Directive 8020's glowing frame lines around its prompts) -- the
        // frame brighter than the scene under it: kept as HUD laid over the moved scene (a = 0), not moved with it
        // t24: only where the HUD textures themselves have colour (t8 the first, t11 the second's green and red) -- t23 took
        // any place brighter than the scene copy, and bright edges of the scene (lamps) were held as HUD
        // 1.0.61 t6: beside the HUD (a pixel or two, its soft edge and what the effects after it spread into the frame) -- held
        // as shown, else that fringe moved with the scene as a faint second outline (Townfall's button prompts)
        if (ua <= 0.004)
        {
            float an = 0.0;
            // t8: 4 px around (soft shadows wider than 2 px moved as a faint grey copy), and from a lower alpha on
            [unroll] for (int y = -2; y <= 2; y++)
                [unroll] for (int x = -2; x <= 2; x++)
                {
                    // (1.0.80 t17, with interpolation: every other row and column a pixel on -- every second pixel alone missed half of the
                    // band beside a one-pixel line)
                    const int2 st = (gFlags & 8388608u) != 0 ? int2(0, 0) : int2(y & 1, x & 1);
                    an = max(an, hFinal.Load(int3(clamp(qb + int2(x, y) * 2 + st, int2(0, 0), int2(fw, fh) - 1), 0)).a);
                }
            if (an > 0.02) return float4(max(shown, 0.0), 1.0);
        }
        [branch] if (ua > 0.004) { const float wk = HudWash(ub, ua, kind, us); if (wk >= 0.0) return WashLayer(wk); }
        if (ua > 0.004 && (gFlags & 16777216u) != 0) return float4(max(shown, 0.0), 1.0);   // t7: all or nothing
        // 1.0.66 t11, HudCaptureAfterHud: what the game drew onto the frame after its HUD textures (the copy is from just before
        // those last draws) -- held as shown where the frame differs from it, wherever the (bent) HUD textures are; t9 held
        // the Exodus demo's two icons only where the unbent texture happened to have its panel beside them
        if (ua <= 0.004 && gBend.w > 0.5)
        {
            // 1.0.71: compared with the frame from before ReShade's effects where it is given (t5 its red and green, t6 its
            // blue): a CRT shader's mask, scanlines and grain made the finished frame differ from the scene copy everywhere
            float3 cmp = shown;
            if ((gFlags & 67108864u) != 0)
            {
                uint aw, ah;
                gMv.GetDimensions(aw, ah);
                const int3 aq = int3(clamp(int2(ug * float2(aw, ah)), int2(0, 0), int2(aw, ah) - 1), 0);
                cmp = float3(gMv.Load(aq), gDepth.Load(aq));
            }
            const float3 e = abs(cmp - h);
            if (max(max(e.r, e.g), e.b) > 0.02) return float4(max(shown, 0.0), 1.0);
        }
        if (ua <= 0.004)
        {
            const float3 ca = hFinal.Load(int3(qb, 0)).rgb;
            uint mw, mh;
            gMvPrev.GetDimensions(mw, mh);
            const float2 cb = gMvPrev.Load(int3(clamp(int2(ub * float2(mw, mh)), int2(0, 0), int2(mw, mh) - 1), 0));
            const float ui = max(max(max(ca.r, ca.g), ca.b), max(cb.x, cb.y));
            if (ui < 0.01 || max(max(hud.r, hud.g), hud.b) < 0.004) return float4(0.0, 0.0, 0.0, 0.0);
        }
        return float4(hud, ua);
    }
    if (kind == 4 || kind == 5)
    {
        // t88: on the weapon: not held, it moves with it (PSWarpRide1). t10 the motion's nearness
        [branch] if (gHudMode == 7 && RideZone(us))
        {
            uint rw, rh;
            hPrev.GetDimensions(rw, rh);
            if (hPrev.Load(int3(clamp(int2(us * float2(rw, rh)), int2(0, 0), int2(rw, rh) - 1), 0)) >= gHudThr) return float4(0.0, 0.0, 0.0, 0.0);
        }
        // 1.0.60 t11: the game's own HUD layer (Unreal Engine: a texture the frame's size the HUD is drawn into and blended over
        // the scene with) -- its alpha is the HUD's transparency; solid sooner, as for kind 3; its colour from the frame shown
        uint lw, lh, uw, uh;
        hLess.GetDimensions(lw, lh);
        hUi.GetDimensions(uw, uh);
        const float2 ub = HudBend(ug);                       // 1.0.66: the HUD texture where the game bends it onto the screen
        const float4 u0 = UiTex(clamp(int2(ub * float2(lw, lh)), int2(0, 0), int2(lw, lh) - 1));
        float ua = u0.a;
        // t32: HUD drawn into the texture with colour but (almost) no alpha -- added light (Mortal Shell's stamina bar under its
        // health bar, glows): its brightness counts as cover, else that part was taken as scene and moved
        float uc = max(max(u0.r, u0.g), u0.b);
        if (kind == 5)                                       // t18: a second HUD texture
        {
            const float4 u1 = hFinal.Load(int3(clamp(int2(ub * float2(fw, fh)), int2(0, 0), int2(fw, fh) - 1), 0));
            ua = max(ua, u1.a);
            uc = max(uc, max(max(u1.r, u1.g), u1.b));
        }
        ua = max(ua, saturate(uc));
        const float3 shown = hUi.Load(int3(clamp(int2(uv * float2(uw, uh)), int2(0, 0), int2(uw, uh) - 1), 0)).rgb;
        // 1.0.61 t6: all or nothing, and a pixel or two beside it held too (as kind 3 since t46). The scene under see-through
        // HUD isn't known here: shown x a for a part-transparent pixel took out only that share of the HUD, the rest stayed in
        // the scene and moved with it -- text doubled with a shifted copy of its soft edges and shadow (Townfall's prompts)
        // t8: held from a lower alpha (0.004), and 4 px around -- a soft shadow under Townfall's prompt icons, faint and wider
        // than 2 px, still moved with the scene as a grey copy beside them
        if (ua <= 0.004)
        {
            float an = 0.0;
            [unroll] for (int y = -2; y <= 2; y++)
                [unroll] for (int x = -2; x <= 2; x++)
                {
                    const int2 st = (gFlags & 8388608u) != 0 ? int2(0, 0) : int2(y & 1, x & 1);   // t17, as for kind 6
                    const float4 un = UiTex(clamp(int2(ub * float2(lw, lh)) + int2(x, y) * 2 + st, int2(0, 0), int2(lw, lh) - 1));
                    an = max(an, max(un.a, max(max(un.r, un.g), un.b)));
                }
            if (an <= 0.02) return float4(0.0, 0.0, 0.0, 0.0);
        }
        else
        {
            [branch] if (HudGlow(ub, ua, kind, (float)lh)) return float4(0.0, 0.0, 0.0, 0.0);
            const float wk = HudWash(ub, ua, kind, us); [branch] if (wk >= 0.0) return WashLayer(wk);
        }
        [branch] if (kind == 4 && gHMap.x >= 0.0 && HudUnshown(int2(ub * float2(lw, lh)), uv)) return float4(0.0, 0.0, 0.0, 0.0);
        return float4(max(shown, 0.0), 1.0);
    }
    if (kind == 3)
    {
        // 1.0.60 HUD capture: hFinal is the game's target with its HUD, hLess the same before it -- both before the game's last
        // pass, so they differ only by the HUD. Its transparency is estimated from that difference; its colour is the frame
        // shown (hUi) times it -- solid HUD shown as rendered, see-through HUD faded toward the moved scene.
        const float3 h = hLess.Load(int3(q, 0)).rgb;
        const float3 e = abs(f - h);
        float d = max(max(e.r, e.g), e.b);
        if ((gFlags & 8) != 0) d /= 0.2 + max(max(max(abs(f.r), abs(f.g)), abs(f.b)), max(max(abs(h.r), abs(h.g)), abs(h.b)));
        // t9: solid sooner (t1 3x -> 1x the threshold): the colour comes from the frame shown, so a see-through part of the
        // HUD (God of War Ragnarok's compass band) carried the scene under it unmoved into the moved one -- held as rendered
        // now, while only a faint wash over the screen (a small difference) still lets the scene move under it
        const float t0 = gHudThr * 0.25, t1 = gHudThr;
        uint uw, uh;
        hUi.GetDimensions(uw, uh);
        if (d <= t0)
        {
            // t46: beside the HUD, where the frame shown is in another encoding -- held with it (see below)
            const float3 s0 = hUi.Load(int3(clamp(int2(uv * float2(uw, uh)), int2(0, 0), int2(uw, uh) - 1), 0)).rgb;
            const float3 e0 = abs(s0 - f);
            float d0 = max(max(e0.r, e0.g), e0.b);
            if ((gFlags & 8) != 0) d0 /= 0.2 + max(max(abs(f.r), abs(f.g)), abs(f.b));
            if (d0 <= gHudThr * 0.5) return float4(0.0, 0.0, 0.0, 0.0);
            float dn = 0.0;
            // t17: two pixels beside the HUD, not one (its soft glow)
            [unroll] for (int y = -2; y <= 2; y++)
                [unroll] for (int x = -2; x <= 2; x++)
                {
                    const int2 nq = clamp(q + int2(x, y), int2(0, 0), int2(fw, fh) - 1);
                    const float3 en = abs(hFinal.Load(int3(nq, 0)).rgb - hLess.Load(int3(nq, 0)).rgb);
                    float m = max(max(en.r, en.g), en.b);
                    if ((gFlags & 8) != 0) m /= 0.2 + max(max(abs(f.r), abs(f.g)), abs(f.b));
                    dn = max(dn, m);
                }
            if (dn <= t0) return float4(0.0, 0.0, 0.0, 0.0);
            return float4(max(s0, 0.0), 1.0);
        }
        const float a = saturate((d - t0) / (t1 - t0));
        const float3 shown = hUi.Load(int3(clamp(int2(uv * float2(uw, uh)), int2(0, 0), int2(uw, uh) - 1), 0)).rgb;
        // t44: where the frame shown is the captured picture itself (the game's last pass left it as it was: God of War 2018),
        // the scene under see-through HUD is known -- the HUD as blended, shown - (1 - a) x the picture before it, which the
        // presenter takes out wholly (shown x a left the HUD's soft parts in the scene, and they moved with it)
        const float3 es = abs(shown - f);
        float ds = max(max(es.r, es.g), es.b);
        if ((gFlags & 8) != 0) ds /= 0.2 + max(max(abs(f.r), abs(f.g)), abs(f.b));
        if (ds <= gHudThr * 0.5) return float4(max(shown - (1.0 - a) * h, 0.0), a);
        // t46: the frame shown in another encoding (God of War 2018 in HDR: its last pass turns the picture into PQ) -- the
        // scene under see-through HUD isn't known, and shown x a for a part-transparent pixel left that part of the HUD in
        // the scene, moved with it (doubled outlines and edges). All or nothing here instead, and the pixels beside the HUD
        // (its faint fringe) held with it: shown x 1 is the HUD and scene exactly, which the presenter takes out wholly
        return float4(max(shown, 0.0), 1.0);
    }
    if (kind == 1 || kind == 2)
    {
        uint uw, uh;
        hUi.GetDimensions(uw, uh);
        const float4 u = hUi.Load(int3(clamp(int2(uv * gUMap.xy + gUMap.zw), int2(0, 0), int2(uw, uh) - 1), 0));
        float4 r = float4(0.0, 0.0, 0.0, 0.0);
        if (kind == 1) r = float4(max(u.rgb, 0.0), saturate(u.a));
        else
        {
            const float a = saturate(u.r);
            if (a > 0.0)
            {
                uint lw, lh;
                hLess.GetDimensions(lw, lh);
                const float3 h = hLess.Load(int3(clamp(int2(uv * gHMap.xy + gHMap.zw), int2(0, 0), int2(lw, lh) - 1), 0)).rgb;
                r = float4(max(f - (1.0 - a) * h, 0.0), a);
            }
        }
        // 1.0.60 t33: with the HUD capture, a HUD texture of the game's own the HUD buffers it hands over leave out (Control's
        // crosshair): t10 its alpha, t11 its green and red (unbound: 0) -- held where it covers more, its colour from the frame
        uint pw, ph;
        hPrev.GetDimensions(pw, ph);
        if (pw > 1)
        {
            const int2 cq = clamp(int2(uv * float2(pw, ph)), int2(0, 0), int2(pw, ph) - 1);
            const float2 cb = gMvPrev.Load(int3(cq, 0));
            const float cc = max(hPrev.Load(int3(cq, 0)), max(cb.x, cb.y));
            if (kind == 2)
            {
                // t34: with the game's HUD-less picture, the captured texture's own transparency and the HUD as it was
                // blended (frame - (1 - a) x HUD-less): see-through parts let the scene move under them
                const float a2 = saturate(cc);
                if (a2 > r.a + 0.004)
                {
                    uint lw, lh;
                    hLess.GetDimensions(lw, lh);
                    const float3 h = hLess.Load(int3(clamp(int2(uv * gHMap.xy + gHMap.zw), int2(0, 0), int2(lw, lh) - 1), 0)).rgb;
                    r = float4(max(f - (1.0 - a2) * h, 0.0), a2);
                }
            }
            else
            {
                const float a2 = saturate((cc - 0.02) / 0.3);
                if (a2 > r.a) r = float4(max(f * a2, 0.0), a2);
            }
        }
        return r;
    }
    uint lw, lh;
    hLess.GetDimensions(lw, lh);
    const float3 h = hLess.Load(int3(clamp(int2(uv * gHMap.xy + gHMap.zw), int2(0, 0), int2(lw, lh) - 1), 0)).rgb;
    const float3 e = abs(f - h);
    float d = max(max(e.r, e.g), e.b);
    if ((gFlags & 8) != 0) d /= 0.2 + max(max(max(abs(f.r), abs(f.g)), abs(f.b)), max(max(abs(h.r), abs(h.g)), abs(h.b)));   // linear: relative
    const float t0 = gHudThr * 0.5, t1 = gHudThr * 4.0;
    if ((gFlags & 16777216u) != 0)
    {
        // 1.0.61 t7: the HUD capture's scene copy -- all or nothing, and a pixel or two beside it held too
        float dn = d;
        [unroll] for (int y = -1; y <= 1; y++)
            [unroll] for (int x = -1; x <= 1; x++)
            {
                const int2 nq = clamp(q + int2(x, y) * 2, int2(0, 0), int2(fw, fh) - 1);
                const float2 nuv = (float2(nq) + 0.5) / float2(fw, fh);
                const float3 en = abs(hFinal.Load(int3(nq, 0)).rgb -
                                      hLess.Load(int3(clamp(int2(nuv * gHMap.xy + gHMap.zw), int2(0, 0), int2(lw, lh) - 1), 0)).rgb);
                float m = max(max(en.r, en.g), en.b);
                if ((gFlags & 8) != 0) m /= 0.2 + max(max(abs(f.r), abs(f.g)), abs(f.b));
                dn = max(dn, m);
            }
        if (dn <= t0) return float4(0.0, 0.0, 0.0, 0.0);
        { const float rl = RimLight(uv, 0.2); [branch] if (rl >= 0.0) return float4(-1.0, 0.0, 0.0, 1.0 - rl); }
        return float4(max(f, 0.0), 1.0);
    }
    if (d <= t0) return float4(0.0, 0.0, 0.0, 0.0);
    const float a = saturate((d - t0) / (t1 - t0));
    return float4(max(f - (1.0 - a) * h, 0.0), a);
}
// 1.0.80 t14: gLayerKind + 10 -- the small layer, one channel (16 MB at 4K, not 63). Only for the kinds that are all or nothing (4, 5):
// where they hold the HUD, its colour is the frame's own, so it needn't be kept: 1 = held, 0 = nothing, below 0 = a dark rim, minus
// the light it lets through. The presenter puts the colour back (dx/bfi_presenter.cpp, LayerTexel).
float4 PSWarpHudLayer(float4 pos : SV_Position) : SV_Target
{
    const bool small_ = gLayerKind > 9.5;
    const float4 l = HudLayerOf(pos, (int)(gLayerKind - (small_ ? 10.0 : 0.0) + 0.5));
    if (!small_) return l;
    return float4(l.r < 0.0 ? l.a - 1.0 : (l.a > 0.5 ? 1.0 : 0.0), 0.0, 0.0, 0.0);
}

// 1.0.75 test (FrameWarpMeasuredWhereWrong; as the Vulkan layer's measfix.comp): where the game's motion doesn't fit what
// moves on the screen (a character whose vectors move him like the scenery), which parts take the motion measured from
// the picture instead. Once per pair of frames, at the measured motion's 1/8 size, after it is measured.
//   xy = the measured motion here (uv per game frame), its 3x3 neighbours weighted by how sure the measuring is of each
//   z  = how much to use it, 0..1: 1 where the game's motion and the measured motion disagree and something clearly
//        farther lies within 160 px (the game's depth) -- a thing in front of what is behind it; walls, ground and fog
//        keep the game's vectors. Blended half with the pair before (tc), so a cell fades in and out.
//   w  = how near that farther thing is (nearness): the per-refresh shader gives the measured motion only to pixels
//        clearly nearer than it, so the switch follows the outline in the game's depth, not the cells.
//        -1: the two disagree here but nothing is in front (the game's kept; FrameWarpVectorsDebug tints it)
// ta = the measured motion at 1/8 (z = how sure), tb = the game's motion texture (w = nearness, -1 the HUD), tc = the
// map of the pair before. texel = 1 / this map's size, texel2 = 1 / the game frame's size.
float4 WFixGame(float2 uv)
{
    uint gw, gh;
    tb.GetDimensions(gw, gh);
    return tb.Load(int3(clamp(int2(uv * float2(gw, gh)), int2(0, 0), int2(gw, gh) - 1), 0));
}
// t13: the measured motion of cell c (its 3x3, weighted by how sure), and whether it disagrees with the game's there
bool WFixOff(int2 c, float2 fsz, out float4 gOut, out float2 fOut, out float fwOut)
{
    uint tw, th;
    ta.GetDimensions(tw, th);
    float2 fm = float2(0.0, 0.0);
    float fw = 0.0;
    [unroll] for (int k = 0; k < 9; k++)
    {
        const float4 t = ta.Load(int3(clamp(c + int2(k % 3 - 1, k / 3 - 1), int2(0, 0), int2(tw, th) - 1), 0));
        const float w = saturate(t.z) * (k == 4 ? 2.0 : 1.0);
        fm += t.xy * w;
        fw += w;
    }
    const float2 f = fw > 1e-3 ? fm / fw : float2(0.0, 0.0);
    const float4 g = WFixGame((float2(c) + 0.5) * texel);
    gOut = g; fOut = f; fwOut = fw;
    if (!(fw > 3.0 && g.w >= -0.5)) return false;
    const float2 gm = g.z > 0.5 ? g.xy * fsz : float2(0.0, 0.0), mm = f * fsz;
    const float lf = length(mm), lg = length(gm), dd = length(mm - gm);
    return (lf > 2.0 && lg < 0.25 * lf && dd > 2.0) || dd > max(2.0, 0.5 * max(lf, lg));
}
// 1.0.80 t64: the motion the flash is moved by -- the game's (ta) with the measured one (tb, PSWarpFix's map) where that takes over. The
// size of the game's motion.
float4 PSWarpMix(float4 pos : SV_Position) : SV_Target
{
    const float4 r = ta.Load(int3(int2(pos.xy), 0));
    if (r.w < -0.5) return r;
    const float edge = r.z > 3.5 ? 4.0 : 0.0;            // the mark of an edge (1.0.79) kept
    const float4 g = float4(r.xy, r.z - edge, r.w);
    const float2 uv = pos.xy * texel;
    const float4 m = tb.SampleLevel(linClamp, uv, 0);
    if (!(m.z > 0.02)) return r;
    uint fw, fh;
    tb.GetDimensions(fw, fh);
    const float far = tb.Load(int3(clamp(int2(uv * float2(fw, fh)), int2(0, 0), int2(fw, fh) - 1), 0)).w;
    const float k = min(m.z, 1.0) * (far > 0.0 ? smoothstep(1.1, 1.3, g.w / far) : 1.0);
    if (k <= 0.0) return r;
    return float4(lerp(g.z > 0.5 ? g.xy : float2(0.0, 0.0), m.xy, k), max(g.z, 1.0) + edge, g.w);
}
float4 PSWarpFix(float4 pos : SV_Position) : SV_Target
{
    const int2 q = int2(pos.xy);
    const float2 uv = pos.xy * texel;
    const float2 fsz = 1.0 / texel2;
    const float4 old = tc.Load(int3(q, 0));
    const float oz = (old.z >= 0.0 && old.z <= 1.0) ? old.z : 0.0;    // undefined at first: none
    const float ow = (old.w > 0.0 && old.w < 1e4) ? old.w : 0.0;
    const float2 oxy = (abs(old.x) < 1.0 && abs(old.y) < 1.0) ? old.xy : float2(0.0, 0.0);
    float raw = 0.0, far = ow;
    float4 g;
    float2 f;
    float fw;
    const bool off = WFixOff(q, fsz, g, f, fw);
    if (!(fw > 1e-3)) f = oxy;
    if (off)
    {
        float farW = 1e9;
        [unroll] for (int k = 0; k < 8; k++)
        {
            const float a = (float)k * 0.7853982;
            const float4 n = WFixGame(uv + float2(cos(a), sin(a)) * 160.0 * texel2);
            if (n.z > 0.5 && n.w >= -0.5 && n.w < g.w * 0.8) farW = min(farW, n.w);
        }
        // t13: the whole thing must disagree, not parts of it -- of the cells on the same thing (nearness within 15%) in
        // 16 directions out to 8 cells (64 px), at least 60% (a character whose vectors are all wrong; not a swinging
        // skirt or a leg, where the game's vectors hold the animation and the coarse measured motion blurs it)
        int same = 0, offN = 0;
        if (farW < 1e8)
            [loop] for (int r = 4; r <= 8; r += 4)
                [loop] for (int k = 0; k < 8; k++)
                {
                    const float a = ((float)k + (r == 8 ? 0.5 : 0.0)) * 0.7853982;
                    const int2 c = q + int2(round(float2(cos(a), sin(a)) * (float)r));
                    float4 gn; float2 fn; float fwn;
                    const bool o = WFixOff(c, fsz, gn, fn, fwn);
                    if (gn.z > 0.5 && gn.w >= -0.5 && abs(gn.w - g.w) < 0.15 * g.w) { same++; if (o) offN++; }
                }
        if (farW < 1e8 && same >= 3 && (float)offN >= 0.6 * (float)same) { raw = 1.0; far = max(farW, 1e-6); }
        else if (farW >= 1e8) far = -1.0;
    }
    return float4(f, lerp(oz, raw, 0.5), far);
}

// 1.0.77 test (FrameWarpKeepShadows; as the Vulkan layer's shademap.comp, more there): the light on moving ground, on a small map, once
// per pair of frames. x = the ground's brightness around the place (log), y = how much it changed in the same place since the
// frame before, z = as if it had moved with the ground (large where that can't be seen), all times w; w = 1 where usable.
// ta = this frame, tb = the game's motion texture, tc = the frame before. wmode: 1 HDR10 (PQ), 2 a HUD layer; bits 8..: game
// frames between the two, in 256ths.
Texture2D<float4> wLayer : register(t14);
float WShLum(float3 c) { return max(dot(c, float3(0.2627, 0.6780, 0.0593)), 0.0); }
float WShLin(float e)   // PQ to linear (1 = 80 nits)
{
    float p = pow(saturate(e), 1.0 / 78.84375);
    return pow(max(p - 0.8359375, 0.0) / (18.8515625 - 18.6875 * p), 1.0 / 0.1593017578125) * 125.0;
}
float4 PSWarpShade(float4 pos : SV_Position) : SV_Target
{
    const float4 none = float4(0.0, 0.0, 0.0, 0.0);
    float2 size = 1.0 / texel2, x = pos.xy * texel * size, toPx = size * (float(wmode >> 8) / 256.0);
    float4 g0 = WFixGame(texel2 * x);
    float2 mv = g0.xy * toPx;
    float ml = length(mv);
    if (g0.z < 0.5 || g0.w < -0.5 || ml < 3.0) return none;
    const float R = size.y / 45.0;
    float2 al = mv / ml, ac = float2(-al.y, al.x), s = float2(0.0, 0.0), m = float2(0.0, 0.0);
    float n = 0.0, nm = 0.0;
    [loop] for (int j = -1; j <= 1; j++)
        [loop] for (int i = -5; i <= 5; i++)
        {
            float2 a = x + ac * (R * (float(i) + 0.33 * float(j)) / 5.0) + al * (R * 0.12 * float(j));
            if (any(a < 0.5) || any(a > size - 0.5)) continue;
            float4 g = WFixGame(texel2 * a);
            if (g.z < 0.5 || g.w < -0.5 || length(g.xy * toPx - mv) > 0.5 * ml) continue;
            float3 f3 = ta.SampleLevel(linClamp, a * texel2, 0).rgb, p3 = tc.SampleLevel(linClamp, a * texel2, 0).rgb;
            if (all(f3 == p3)) continue;
            if ((wmode & 2u) != 0u && any(wLayer.SampleLevel(linClamp, a * texel2, 0) != 0.0)) continue;   // the HUD layer
            float w = 1.0 - 0.7 * float(i * i) / 25.0, f = WShLum(f3);
            s += w * float2(f, WShLum(p3)); n += w;
            float2 b = a - g.xy * toPx;
            float4 h = WFixGame(texel2 * b);
            if (h.z < 0.5 || h.w < -0.5 || length(h.xy * toPx - mv) > 0.5 * ml) continue;
            m += w * float2(f, WShLum(tc.SampleLevel(linClamp, b * texel2, 0).rgb)); nm += w;
        }
    if (n < 4.0) return none;
    s /= n; m /= max(nm, 1e-3);
    if ((wmode & 1u) != 0u) { s = float2(WShLin(s.x), WShLin(s.y)); m = float2(WShLin(m.x), WShLin(m.y)); }
    float2 ls = log(s + 0.002), lm = log(m + 0.002);
    return float4(ls.x, abs(ls.x - ls.y), nm >= 4.0 ? abs(lm.x - lm.y) : 10.0, 1.0);
}

// 1.0.76 test (FrameWarpSelfTuneMeasure): how well three Edge dilation reaches predict the next game frame. Each candidate's
// motion texture (PSWarpGame with that reach, for game frame N: its motion from N-1 to N) moves frame N on by one whole game
// frame -- where frame warp's own search (as WarpShiftGame: three steps, each checked, the nearest that fits) takes each
// pixel from -- and the result is compared with frame N+1 as rendered. Only near depth edges that move against what is
// behind them (where outlines, halos and doubled edges come from); elsewhere the reach changes nothing.
// rgb: each candidate's error there (0..1), a: 0 not an edge, else 1 + 0.999 x the error with no motion at all (how much moved).
Texture2D<float4> scA  : register(t20);   // frame N
Texture2D<float4> scB  : register(t21);   // frame N+1
Texture2D<float4> scM0 : register(t22);   // the candidates' motion for frame N
Texture2D<float4> scM1 : register(t23);
Texture2D<float4> scM2 : register(t24);
cbuffer S : register(b2)
{
    float2 sTexel;     // 1 / the score texture's size
    float2 sPad;
};
float4 ScM(Texture2D<float4> m, float2 uv)
{
    uint w, h;
    m.GetDimensions(w, h);
    return m.Load(int3(clamp(int2(uv * float2(w, h)), int2(0, 0), int2(w, h) - 1), 0));
}
float2 ScPred(Texture2D<float4> m, float2 uv, float2 fsz)
{
    float2 c[3];
    c[0] = ScM(m, uv).xy;
    c[1] = ScM(m, uv - c[0]).xy;
    c[2] = ScM(m, uv - c[1]).xy;
    float2 best = float2(0.0, 0.0), back = float2(0.0, 0.0);
    float bn = -1.0, bk = 2.0;
    [unroll] for (int i = 0; i < 3; i++)
    {
        const float4 g = ScM(m, uv - c[i]);
        if (g.z < 0.5 || g.w < -0.5) continue;
        if (length((g.xy - c[i]) * fsz) < 2.0 && g.w > bn) { bn = g.w; best = c[i]; }
        if (g.w < bk) { bk = g.w; back = c[i]; }
    }
    return bn >= 0.0 ? best : (bk <= 1.0 ? back : float2(0.0, 0.0));
}
float3 ScTone(float3 c) { c = max(c, 0.0); return c / (1.0 + c); }
float ScErr(float3 a, float3 b) { const float3 d = abs(ScTone(a) - ScTone(b)); return saturate((d.r + d.g + d.b) / 3.0); }
float4 PSWarpScore(float4 pos : SV_Position) : SV_Target
{
    const float2 uv = pos.xy * sTexel;
    uint fw, fh;
    scA.GetDimensions(fw, fh);
    const float2 fsz = float2(fw, fh);
    // a depth edge that moves: within 8 frame pixels, a point 3% nearer or farther than another, and their motions apart by
    // over half a pixel (the current reach's texture: its own vectors there, dilation only adds a nearer point's)
    const float4 g0 = ScM(scM1, uv);
    if (g0.z < 0.5 || g0.w < -0.5) return float4(0.0, 0.0, 0.0, 0.0);
    // 1.0.76 (sPad.x = 1, FrameWarpGameMotionScaleCheck; as the Vulkan layer): the vector scale check -- everywhere a candidate
    // moves the picture at least a pixel (the three are the same vectors at different scales), not only at moving depth edges
    if (sPad.x > 0.5)
    {
        const float mx = max(length(ScM(scM0, uv).xy * fsz), max(length(g0.xy * fsz), length(ScM(scM2, uv).xy * fsz)));
        if (mx < 1.0) return float4(0.0, 0.0, 0.0, 0.0);
    }
    else
    {
    float wmin = g0.w, wmax = g0.w, mv = 0.0;
    [unroll] for (int k = 0; k < 8; k++)
    {
        const float a = (float)k * 0.7853982;
        const float4 n = ScM(scM1, uv + float2(cos(a), sin(a)) * 8.0 / fsz);
        if (n.z < 0.5 || n.w < -0.5) continue;
        wmin = min(wmin, n.w); wmax = max(wmax, n.w);
        mv = max(mv, length((n.xy - g0.xy) * fsz));
    }
    if (!(wmax > wmin * 1.03 && mv > 0.5)) return float4(0.0, 0.0, 0.0, 0.0);
    }
    const float3 real = scB.SampleLevel(linClamp, uv, 0).rgb;
    float3 e;
    e.r = ScErr(scA.SampleLevel(linClamp, uv - ScPred(scM0, uv, fsz), 0).rgb, real);
    e.g = ScErr(scA.SampleLevel(linClamp, uv - ScPred(scM1, uv, fsz), 0).rgb, real);
    e.b = ScErr(scA.SampleLevel(linClamp, uv - ScPred(scM2, uv, fsz), 0).rgb, real);
    const float base = ScErr(scA.SampleLevel(linClamp, uv, 0).rgb, real);
    return float4(e, 1.0 + 0.999 * base);
}

// 1.0.80 t65, with vectors made from the camera (dx/bfi_gamecam11.h): the motion of what moves by itself, people mostly, measured from its own
// places alone. The game marks them; the picture's own motion near their outline was half the background's, and a turning camera tore their
// edges off (Assassin's Creed Unity). Compared are brightness, how much of a patch is theirs, and how near it is, coarse to fine, from three
// starts: standing still on the screen (who the camera follows), standing in the world, and what the coarser level found.
// frame + game flow -> what moves by itself: r brightness, g how much of it there is, b how near (each times g), a 1
float4 PSWarpOwnLuma(float4 pos : SV_Position) : SV_Target
{
    const float2 uv = pos.xy * texel;
    uint gw, gh;
    tb.GetDimensions(gw, gh);
    float4 s = float4(0.0, 0.0, 0.0, 0.0);
    [unroll] for (int i = 0; i < 4; i++)
    {
        const float2 u = uv + texel2 * float2((i & 1) != 0 ? 1.0 : -1.0, (i & 2) != 0 ? 1.0 : -1.0);
        const float4 g = tb.Load(int3(clamp(int2(u * float2(gw, gh)), int2(0, 0), int2(gw, gh) - 1), 0));
        if (g.z > 0.5 || g.w < -0.5) continue;
        s += float4(WLuma(ta.SampleLevel(linClamp, u, 0).rgb), 1.0, g.w, 0.0);
    }
    return float4(0.25 * s.rgb, 1.0);
}
float4 PSWarpOwnDown(float4 pos : SV_Position) : SV_Target { return ta.SampleLevel(linClamp, pos.xy * texel, 0); }
#define OWN_N max(float((wmode >> 8) & 15u), 1.0)     // game frames between the two
float OwnCost(float2 uv, float2 f, float4 cur[9])
{
    float s = 0.0, n = 0.0;
    [unroll] for (int i = 0; i < 9; i++)
    {
        const float4 c = cur[i], o = tb.SampleLevel(linClamp, uv + kTap[i] * texel - f, 0);
        const float k = min(c.g, o.g);
        if (k > 0.02) s += k * (min(abs(c.r / c.g - o.r / o.g), 0.25) + 0.3 * min(abs(c.b / c.g - o.b / o.g) / max(c.b / c.g, 1e-6), 0.5));
        s += 0.4 * abs(c.g - o.g);
        n += max(c.g, o.g);
    }
    return s / max(n, 1e-3);
}
// ta, tb: PSWarpOwnLuma's levels now and one frame before, tc the level above's answer (wmode & 1), td the game flow (xy where z = 0: as if it stood still in the world)
float4 PSWarpOwn(float4 pos : SV_Position) : SV_Target
{
    const float2 uv = pos.xy * texel;
    float4 cur[9]; float4 all_ = float4(0.0, 0.0, 0.0, 0.0);
    [unroll] for (int i = 0; i < 9; i++) { cur[i] = ta.SampleLevel(linClamp, uv + kTap[i] * texel, 0); all_ += cur[i]; }
    if (all_.g < 0.05) return float4(0.0, 0.0, 0.0, 0.0);
    float2 best = float2(0.0, 0.0);
    float bestC = OwnCost(uv, best, cur);
    {   // standing in the world: the mean over its own places here
        float3 w = float3(0.0, 0.0, 0.0);
        [unroll] for (int k = 0; k < 9; k++) { const float4 g = td.SampleLevel(linClamp, uv + kTap[k] * texel, 0); const float4 g1 = td.Load(int3(int2((uv + kTap[k] * texel) / texel2), 0)); if (g1.z < 0.5 && g1.w > -0.5) w += float3(g1.xy, 1.0); }
        if (w.z > 0.5) { const float2 wm = w.xy / w.z * OWN_N; const float c = OwnCost(uv, wm, cur); if (c < bestC) { bestC = c; best = wm; } }
    }
    float2 lead = best;
    if ((wmode & 1u) != 0)
    {
        uint cw, ch;
        tc.GetDimensions(cw, ch);
        const float2 ct = 1.0 / float2(cw, ch);
        const int2 q = int2(uv / ct);
        [loop] for (int y = -1; y <= 1; y++) [loop] for (int x = -1; x <= 1; x++)
        {
            const float4 a = tc.Load(int3(clamp(q + int2(x, y), int2(0, 0), int2(cw, ch) - 1), 0));
            if (a.z < 0.5) continue;
            const float c = OwnCost(uv, a.xy, cur) + 0.001 * float(abs(x) + abs(y));
            if (c < bestC) { bestC = c; best = a.xy; }
        }
        lead = best;
    }
    else
    {
        const float2 from[2] = { float2(0.0, 0.0), best };
        [loop] for (int k = 0; k < 2; k++) [loop] for (int y = -3; y <= 3; y++) [loop] for (int x = -3; x <= 3; x++)
        {
            const float2 f = from[k] + float2(x, y) * texel;
            const float c = OwnCost(uv, f, cur) + 0.001 + 0.0005 * length(float2(x, y));
            if (c < bestC) { bestC = c; best = f; }
        }
        lead = best;
    }
    static const float2 kR[8] = { float2(-1.0, -1.0), float2(0.0, -1.0), float2(1.0, -1.0), float2(-1.0, 0.0), float2(1.0, 0.0), float2(-1.0, 1.0), float2(0.0, 1.0), float2(1.0, 1.0) };
    float stepPx = 1.0;
    const int rounds = (wmode & 2u) != 0 ? 4 : 2;
    [loop] for (int r = 0; r < rounds; r++)
    {
        const float2 base = best;
        [loop] for (int k = 0; k < 8; k++)
        {
            const float2 f = base + kR[k] * (stepPx * texel);
            const float c = OwnCost(uv, f, cur) + 0.0005 + 0.02 * max(length((f - lead) / texel) - 0.5, 0.0);
            if (c < bestC) { bestC = c; best = f; }
        }
        stepPx *= 0.5;
    }
    return float4(best, 1.0 + bestC, all_.b / all_.g);
}
// ta the game flow, tb PSWarpOwn's last level, tc td its brightness now and before (1/4)
float4 PSWarpOwnMix(float4 pos : SV_Position) : SV_Target
{
    const float4 r = ta.Load(int3(int2(pos.xy), 0));
    if (r.w < -0.5) return r;
    const float edge = r.z > 3.5 ? 4.0 : 0.0;
    if (r.z - edge > 0.5) return r;
    const float2 uv = pos.xy * texel;
    uint cw, ch, lw, lh;
    tb.GetDimensions(cw, ch); tc.GetDimensions(lw, lh);
    const float2 p = uv * float2(cw, ch) - 0.5, lt = 1.0 / float2(lw, lh);
    const int2 q = int2(floor(p + 0.5));
    float3 s = float3(0.0, 0.0, 0.0);
    float2 v[9]; float w[9]; float e[9]; float lo = 1e9;
    [loop] for (int i = 0; i < 9; i++)
    {
        const int2 c = q + int2(i % 3 - 1, i / 3 - 1);
        w[i] = 0.0; v[i] = float2(0.0, 0.0); e[i] = 1e9;
        if (any(c < 0) || any(c >= int2(cw, ch))) continue;
        const float4 a = tb.Load(int3(c, 0));
        if (a.z < 0.5) continue;
        v[i] = a.xy;
        const float2 d = float2(c) - p;
        w[i] = exp(-dot(d, d) * 1.2);
        float k = 0.0, n = 0.0;
        [unroll] for (int j = 0; j < 5; j++)
        {
            const float2 o = j == 4 ? float2(0.0, 0.0) : float2((j & 1) != 0 ? 1.0 : -1.0, (j & 2) != 0 ? 1.0 : -1.0);
            const float4 x = tc.SampleLevel(linClamp, uv + o * lt, 0), y = td.SampleLevel(linClamp, uv + o * lt - a.xy, 0);
            const float m = min(x.g, y.g);
            if (m > 0.02) k += m * (min(abs(x.r / x.g - y.r / y.g), 0.25) + 0.3 * min(abs(x.b / x.g - y.b / y.g) / max(x.b / x.g, 1e-6), 0.5));
            k += 0.15 * abs(x.g - y.g); n += max(x.g, y.g);
        }
        e[i] = k / max(n, 1e-3); lo = min(lo, e[i]);
    }
    if (lo > 1e8) return float4(r.xy, 2.0 + edge, r.w);
    [loop] for (int i2 = 0; i2 < 9; i2++) { const float x = (e[i2] - lo) / 0.01; s += float3(v[i2], 1.0) * w[i2] * exp(-min(x * x, 40.0)); }
    return float4(s.xy / max(s.z, 1e-12) / OWN_N, 2.0 + edge, r.w);
}

// t66: made to agree: in plain cloth everything matches everything, and each patch had chosen for itself. Each place takes, of the motions around it, the one
// that lies nearest to all of them (those as near to the camera count) and still matches the picture. (ta, tb as PSWarpOwn's last level, tc the motion so far)
float4 PSWarpOwnEven(float4 pos : SV_Position) : SV_Target
{
    const int2 q = int2(pos.xy);
    const float4 me = tc.Load(int3(q, 0));
    if (me.z < 0.5) return me;
    const float2 uv = pos.xy * texel;
    uint cw, ch;
    tc.GetDimensions(cw, ch);
    float4 cur[9];
    [unroll] for (int i = 0; i < 9; i++) cur[i] = ta.SampleLevel(linClamp, uv + kTap[i] * texel, 0);
    float3 n[25]; float2 mean = float2(0.0, 0.0); float sum = 0.0;
    [unroll] for (int k = 0; k < 25; k++)
    {
        const int2 o = int2(k % 5 - 2, k / 5 - 2) * (wmode < 2u ? 2 : 1);
        const float4 a = tc.Load(int3(clamp(q + o, int2(0, 0), int2(cw, ch) - 1), 0));
        const float near_ = abs(a.w - me.w) / max(me.w, 1e-6);
        const float w = a.z < 0.5 ? 0.0 : exp(-min(near_ * near_ * 100.0, 20.0)) * exp(-(a.z - 1.0) * 20.0) * exp(-dot(float2(o), float2(o)) * 0.02);
        n[k] = float3(a.xy, w); mean += a.xy * w; sum += w;
    }
    mean /= max(sum, 1e-6);
    float2 best = me.xy; float bc = 1e9, bm = me.z - 1.0;
    [loop] for (int j = 0; j < 27; j++)
    {
        const float2 v = j == 25 ? me.xy : j == 26 ? mean : n[min(j, 24)].xy;
        if (j < 25 && n[min(j, 24)].z < 0.02) continue;
        float d = 0.0;
        [loop] for (int m = 0; m < 25; m++) d += n[m].z * min(length((v - n[m].xy) / texel), 6.0);   // in cells of 8 pixels
        const float match = OwnCost(uv, v, cur);
        const float c = d / max(sum, 1e-6) * 0.2 + match;
        if (c < bc) { bc = c; best = v; bm = match; }
    }
    return float4(best, 1.0 + bm, me.w);
}
)HLSL";

static const char *const kWarpEntry[] = { "PSWarpLuma", "PSWarpDown", "PSWarpFlow", "PSWarpSmooth", "PSWarpGame", "PSWarpHud" };
// PSWarpFix (1.0.75 test) is compiled with them too, handed to WarpGpu::Init on its own (kShWarpFix)
// PSWarpHudLayer (1.0.59) is compiled with them but used only by the game's-motion pass (kShWarpHudLayer)
static const int kWarpShN = 6;

struct WarpConstants
{
    float    texelX, texelY, texel2X, texel2Y;
    uint32_t mode;
};

struct WarpGpu
{
    static const int kLevels = 5;                       // 1/4, 1/8, 1/16, 1/32, 1/64 of the game frame
    ID3D12Resource       *luma[2][kLevels] = {};        // brightness pyramids of the newest frame shown and the one before
    ID3D12Resource       *flow[kLevels] = {};           // motion, per level
    ID3D12Resource       *flowOut[kLevels] = {};        // the last level's motion evened out, one for each level that can
                                                        // be the last: what the per-refresh shader reads
    ID3D12PipelineState  *psoLuma = nullptr, *psoDown = nullptr, *psoFlow = nullptr, *psoSmooth = nullptr, *psoCam = nullptr;
    // 1.0.75 test (FrameWarpMeasuredWhereWrong, PSWarpFix): where the measured motion replaces the game's, at 1/8, two in
    // turn (each pass reads the one before); the per-refresh shader reads fix[fixCur] as t15
    ID3D12Resource       *fix[2] = {};
    // 1.0.77 test (FrameWarpKeepShadows, PSWarpShade): the light on moving ground, 270 rows; next to fix[fixCur] as t16
    ID3D12Resource       *shade = nullptr;
    ID3D12PipelineState  *psoShade = nullptr;
    UINT   shW = 0, shH = 0;
    UINT64 shadeNew = 0, shadeOld = 0;                  // the pair of frames it was made for
    ID3D12PipelineState  *psoFix = nullptr;
    // 1.0.80 t64: the game's motion with the measured one mixed in (PSWarpMix), this frame's and the one before's; made when first wanted
    ID3D12Resource       *mix[2] = {};
    ID3D12PipelineState  *psoMix = nullptr;
    // 1.0.80 t65: what moves by itself, with vectors made from the camera (PSWarpOwn*): its brightness pyramids for the two frames, its motion
    ID3D12Resource       *ownL[2][kLevels] = {}, *ownF[kLevels] = {}, *ownE[kLevels] = {};
    ID3D12PipelineState  *psoOwn[5] = {};                // PSWarpOwnLuma, PSWarpOwnDown, PSWarpOwn, PSWarpOwnMix, PSWarpOwnEven
    UINT64 ownId[2] = {}, ownNew = 0, ownOld = 0; UINT ownGen = 0; int ownCur = 0; bool ownFailed = false;
    UINT64 mixId[2] = {}; UINT mixGen = 0; int mixCur = 0; bool mixFailed = false;
    int   fixCur = 0;
    ID3D12Device         *device = nullptr;             // the presenter's (not owned)
    ID3D12DescriptorHeap *rtvHeap = nullptr;
    ID3D12DescriptorHeap *srvHeap = nullptr;            // the presenter's (not owned)
    UINT  w[kLevels] = {}, h[kLevels] = {};
    UINT  srcW = 0, srcH = 0;
    UINT  srvBase = 0, srvStride = 0, rtvStride = 0;
    int   cur = 0;                                      // which pyramid holds the newest frame
    UINT64 id[2] = {};                                  // the game frame in each pyramid (0 = none)
    double t[2] = {};                                   // and when the game presented it
    UINT64 flowNew = 0, flowOld = 0;                    // the pair of frames the motion texture was measured between
    UINT64 outNew = 0;                                  // 1.0.62: the newer frame of the pair flowOut[Out()] holds
    bool  ok = false;

    static const UINT kSrvCount = 4 * kLevels + 6 + 4 * kLevels;  // descriptors it takes in the presenter's SRV heap (+ 4: each fix map (1.0.75) with the light map (1.0.77) after it; + 2: mix; + 4 levels' worth: what moves by itself, t65)

    static D3D12_RESOURCE_BARRIER Tr(ID3D12Resource *r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b)
    {
        D3D12_RESOURCE_BARRIER br = {};
        br.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        br.Transition.pResource   = r;
        br.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        br.Transition.StateBefore = a;
        br.Transition.StateAfter  = b;
        return br;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE Srv(UINT i) const
    {
        D3D12_GPU_DESCRIPTOR_HANDLE hnd = srvHeap->GetGPUDescriptorHandleForHeapStart();
        hnd.ptr += (UINT64)(srvBase + i) * srvStride;
        return hnd;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE LumaSrv(int p, int l) const { return Srv((UINT)(p * kLevels + l)); }
    D3D12_GPU_DESCRIPTOR_HANDLE FlowSrvAt(int l) const { return Srv((UINT)(2 * kLevels + l)); }
    // The motion texture the per-refresh shader reads.
    // Whole-picture motion: measured down to 1/8 of the frame, averaged widely at 1/32. (Test builds t1-t2 also had
    // motion per 8x8 or 4x4 block; it tore where things moved differently, so it was dropped.)
    static int Last() { return 1; }                     // the level the motion is refined down to (1/8)
    static int Out() { return 3; }                      // the size of the texture the per-refresh shader reads (1/32)
    D3D12_GPU_DESCRIPTOR_HANDLE FlowSrv() const { return Srv((UINT)(3 * kLevels + Out())); }
    D3D12_GPU_DESCRIPTOR_HANDLE FixSrv() const { return Srv((UINT)(4 * kLevels + 2 * fixCur)); }   // 1.0.75 test
    bool FixOk() const { return ok && psoFix && fix[0] && fix[1]; }
    bool ShadeOk() const { return ok && psoShade && shade; }
    D3D12_CPU_DESCRIPTOR_HANDLE Rtv(UINT i) const
    {
        D3D12_CPU_DESCRIPTOR_HANDLE hnd = rtvHeap->GetCPUDescriptorHandleForHeapStart();
        hnd.ptr += (SIZE_T)i * rtvStride;
        return hnd;
    }

    // psBlobs: PSWarpLuma, PSWarpDown, PSWarpFlow, PSWarpSmooth. heap/base: kSrvCount free descriptors in the presenter's SRV heap.
    bool Init(ID3D12Device *dev, ID3D12RootSignature *rootSig, ID3DBlob *vs, ID3DBlob *const *psBlobs,
              ID3D12DescriptorHeap *heap, UINT base, UINT frameW, UINT frameH, ID3DBlob *psFixBlob = nullptr, ID3DBlob *psShadeBlob = nullptr, ID3DBlob *psCamBlob = nullptr, ID3DBlob *psMixBlob = nullptr, ID3DBlob *const *psOwn = nullptr)
    {
        ok = false;
        if (!dev || !rootSig || !vs || !psBlobs[0] || !psBlobs[1] || !psBlobs[2] || !psBlobs[3] || !heap || frameW < 64 || frameH < 64) return false;
        device = dev;
        srvHeap = heap; srvBase = base; srcW = frameW; srcH = frameH;
        srvStride = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        rtvStride = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        w[0] = (frameW + 3) / 4; h[0] = (frameH + 3) / 4;
        for (int l = 1; l < kLevels; l++) { w[l] = (w[l - 1] + 1) / 2; h[l] = (h[l - 1] + 1) / 2; }

        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = rootSig;
        pd.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.RasterizerState.DepthClipEnable = TRUE;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 1;
        pd.SampleDesc.Count = 1;
        bool m = true;
        pd.RTVFormats[0] = DXGI_FORMAT_R16_FLOAT;
        pd.PS = { psBlobs[0]->GetBufferPointer(), psBlobs[0]->GetBufferSize() };
        m = m && SUCCEEDED(dev->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&psoLuma)));
        pd.PS = { psBlobs[1]->GetBufferPointer(), psBlobs[1]->GetBufferSize() };
        m = m && SUCCEEDED(dev->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&psoDown)));
        pd.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT;
        pd.PS = { psBlobs[2]->GetBufferPointer(), psBlobs[2]->GetBufferSize() };
        m = m && SUCCEEDED(dev->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&psoFlow)));
        pd.PS = { psBlobs[3]->GetBufferPointer(), psBlobs[3]->GetBufferSize() };
        m = m && SUCCEEDED(dev->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&psoSmooth)));
        if (m && psFixBlob)   // optional (1.0.75 test)
        {
            pd.PS = { psFixBlob->GetBufferPointer(), psFixBlob->GetBufferSize() };
            if (FAILED(dev->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&psoFix)))) psoFix = nullptr;
        }
        if (m && psMixBlob)
        {
            pd.PS = { psMixBlob->GetBufferPointer(), psMixBlob->GetBufferSize() };
            if (FAILED(dev->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&psoMix)))) psoMix = nullptr;
        }
        for (int i = 0; m && psOwn && i < 5; i++)
        {
            if (!psOwn[i]) break;
            pd.PS = { psOwn[i]->GetBufferPointer(), psOwn[i]->GetBufferSize() };
            if (FAILED(dev->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&psoOwn[i])))) { psoOwn[i] = nullptr; break; }
        }
        if (m && psCamBlob)     // optional (1.0.80 t40): the camera's turn first
        {
            pd.PS = { psCamBlob->GetBufferPointer(), psCamBlob->GetBufferSize() };
            if (FAILED(dev->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&psoCam)))) psoCam = nullptr;
        }
        if (m && psShadeBlob)   // optional (1.0.77 test)
        {
            pd.PS = { psShadeBlob->GetBufferPointer(), psShadeBlob->GetBufferSize() };
            if (FAILED(dev->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&psoShade)))) psoShade = nullptr;
        }

        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.NumDescriptors = 4 * kLevels + 5 + 4 * kLevels;   // + 3: the fix maps (1.0.75), the light map (1.0.77)
        m = m && SUCCEEDED(dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvHeap)));

        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sv.Texture2D.MipLevels = 1;
        for (int i = 0; m && i < 3 * kLevels; i++)
        {
            const int l = i % kLevels;
            const bool isFlow = i >= 2 * kLevels;
            D3D12_RESOURCE_DESC rd = {};
            rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            rd.Width = w[l]; rd.Height = h[l]; rd.DepthOrArraySize = 1; rd.MipLevels = 1;
            rd.Format = isFlow ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R16_FLOAT;
            rd.SampleDesc.Count = 1;
            rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_CLEAR_VALUE cv = {};
            cv.Format = rd.Format;
            ID3D12Resource **slot = isFlow ? &flow[l] : &luma[i / kLevels][l];
            m = SUCCEEDED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                                                       &cv, IID_PPV_ARGS(slot)));
            if (!m) break;
            (*slot)->SetName(isFlow ? L"BFI frame warp motion" : L"BFI frame warp brightness");
            dev->CreateRenderTargetView(*slot, nullptr, Rtv((UINT)i));
            sv.Format = rd.Format;
            D3D12_CPU_DESCRIPTOR_HANDLE sh = srvHeap->GetCPUDescriptorHandleForHeapStart();
            sh.ptr += (SIZE_T)(srvBase + (UINT)i) * srvStride;
            dev->CreateShaderResourceView(*slot, &sv, sh);
        }
        for (int l = 0; m && l < kLevels - 1; l++) m = MakeOut(l);
        if (!m) { Release(); return false; }
        for (int i = 0; psoFix && i < 2; i++)   // optional: without them FrameWarpMeasuredWhereWrong does nothing
        {
            D3D12_RESOURCE_DESC rd = {};
            rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            rd.Width = w[Last()]; rd.Height = h[Last()]; rd.DepthOrArraySize = 1; rd.MipLevels = 1;
            rd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; rd.SampleDesc.Count = 1;
            rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_CLEAR_VALUE cv = {};
            cv.Format = rd.Format;
            if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                                                    &cv, IID_PPV_ARGS(&fix[i])))) { fix[i] = nullptr; break; }
            fix[i]->SetName(L"BFI frame warp: where the measured motion replaces the game's");
            dev->CreateRenderTargetView(fix[i], nullptr, Rtv((UINT)(4 * kLevels + i)));
            sv.Format = rd.Format;
            D3D12_CPU_DESCRIPTOR_HANDLE sh = srvHeap->GetCPUDescriptorHandleForHeapStart();
            sh.ptr += (SIZE_T)(srvBase + 4 * kLevels + 2 * (UINT)i) * srvStride;
            dev->CreateShaderResourceView(fix[i], &sv, sh);
        }
        if (!(fix[0] && fix[1]))   // the per-refresh shader still reads t15: both views on the evened-out motion
        {
            for (int i = 0; i < 2; i++) if (fix[i]) { fix[i]->Release(); fix[i] = nullptr; }
            if (psoFix) { psoFix->Release(); psoFix = nullptr; }
            for (int i = 0; i < 2; i++)
            {
                sv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
                D3D12_CPU_DESCRIPTOR_HANDLE sh = srvHeap->GetCPUDescriptorHandleForHeapStart();
                sh.ptr += (SIZE_T)(srvBase + 4 * kLevels + 2 * (UINT)i) * srvStride;
                dev->CreateShaderResourceView(flowOut[Out()], &sv, sh);
            }
        }
        shH = frameH / 2 < 270 ? frameH / 2 : 270; shW = (frameW * shH + frameH / 2) / frameH;
        if (psoShade)
        {
            D3D12_RESOURCE_DESC rd = {};
            rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            rd.Width = shW; rd.Height = shH; rd.DepthOrArraySize = 1; rd.MipLevels = 1;
            rd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; rd.SampleDesc.Count = 1;
            rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_CLEAR_VALUE cv = {};
            cv.Format = rd.Format;
            if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &cv, IID_PPV_ARGS(&shade)))) shade = nullptr;
            else { shade->SetName(L"BFI frame warp: the light on moving ground"); dev->CreateRenderTargetView(shade, nullptr, Rtv((UINT)(4 * kLevels + 2))); }
        }
        for (int i = 0; i < 2; i++)   // without it the evened-out motion stands in (never read then)
        {
            sv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            D3D12_CPU_DESCRIPTOR_HANDLE sh = srvHeap->GetCPUDescriptorHandleForHeapStart();
            sh.ptr += (SIZE_T)(srvBase + 4 * kLevels + 2 * (UINT)i + 1) * srvStride;
            dev->CreateShaderResourceView(shade ? shade : flowOut[Out()], &sv, sh);
        }
        shadeNew = shadeOld = 0;
        fixCur = 0;
        cur = 0; id[0] = id[1] = 0; t[0] = t[1] = 0.0; flowNew = flowOld = 0; outNew = 0;
        ok = true;
        return true;
    }

    // The evened-out motion texture for `level` as the last one.
    bool MakeOut(int level)
    {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC rd = {};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width = w[level]; rd.Height = h[level]; rd.DepthOrArraySize = 1; rd.MipLevels = 1;
        rd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        rd.SampleDesc.Count = 1;
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE cv = {};
        cv.Format = rd.Format;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                                                   &cv, IID_PPV_ARGS(&flowOut[level])))) return false;
        flowOut[level]->SetName(L"BFI frame warp motion (evened out)");
        device->CreateRenderTargetView(flowOut[level], nullptr, Rtv((UINT)(3 * kLevels + level)));
        D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
        sv.Format = rd.Format;
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sv.Texture2D.MipLevels = 1;
        D3D12_CPU_DESCRIPTOR_HANDLE sh = srvHeap->GetCPUDescriptorHandleForHeapStart();
        sh.ptr += (SIZE_T)(srvBase + 3 * kLevels + (UINT)level) * srvStride;
        device->CreateShaderResourceView(flowOut[level], &sv, sh);
        return true;
    }

    void Release()
    {
        for (int i = 0; i < 2; i++) if (fix[i]) { fix[i]->Release(); fix[i] = nullptr; }
        if (psoFix) { psoFix->Release(); psoFix = nullptr; }
        for (int i = 0; i < 2; i++) if (mix[i]) { mix[i]->Release(); mix[i] = nullptr; }
        if (psoMix) { psoMix->Release(); psoMix = nullptr; }
        mixId[0] = mixId[1] = 0; mixFailed = false;
        for (auto &o : psoOwn) if (o) { o->Release(); o = nullptr; }
        for (int l = 0; l < kLevels; l++) for (ID3D12Resource **o : { &ownL[0][l], &ownL[1][l], &ownF[l], &ownE[l] }) if (*o) { (*o)->Release(); *o = nullptr; }
        ownId[0] = ownId[1] = ownNew = ownOld = 0; ownFailed = false;
        if (shade) { shade->Release(); shade = nullptr; }
        if (psoShade) { psoShade->Release(); psoShade = nullptr; }
        for (int i = 0; i < kLevels; i++) if (flowOut[i]) { flowOut[i]->Release(); flowOut[i] = nullptr; }
        if (psoSmooth) { psoSmooth->Release(); psoSmooth = nullptr; }
        if (psoCam) { psoCam->Release(); psoCam = nullptr; }
        for (int p = 0; p < 2; p++)
            for (int l = 0; l < kLevels; l++) if (luma[p][l]) { luma[p][l]->Release(); luma[p][l] = nullptr; }
        for (int l = 0; l < kLevels; l++) if (flow[l]) { flow[l]->Release(); flow[l] = nullptr; }
        if (psoLuma) { psoLuma->Release(); psoLuma = nullptr; }
        if (psoDown) { psoDown->Release(); psoDown = nullptr; }
        if (psoFlow) { psoFlow->Release(); psoFlow = nullptr; }
        if (rtvHeap) { rtvHeap->Release(); rtvHeap = nullptr; }
        ok = false;
    }

    // Forget the frames seen (frame warp switched off and on again, a gap in the frames).
    void Forget() { id[0] = id[1] = 0; flowNew = flowOld = 0; outNew = 0; shadeNew = shadeOld = 0; mixId[0] = mixId[1] = 0; ownId[0] = ownId[1] = ownNew = ownOld = 0; }

    // The frame the motion of `frameId` would be measured from, if that frame were shown now: 0 = none usable.
    // (The frame before it must be the one shown just before, at most 4 game frames and a quarter second older.)
    UINT64 PairFor(UINT64 frameId, double frameT) const
    {
        const UINT64 oldId = frameId == id[cur] ? id[1 - cur] : id[cur];
        const double oldT  = frameId == id[cur] ? t[1 - cur] : t[cur];
        if (!ok || !oldId || frameId <= oldId || frameId - oldId > 4) return 0;
        if (frameT - oldT > 0.25 || frameT < oldT) return 0;
        return oldId;
    }

    void Pass(ID3D12GraphicsCommandList *list, ID3D12PipelineState *pso, ID3D12Resource *target, UINT rtvIndex,
              UINT tw, UINT th, const WarpConstants &wc)
    {
        D3D12_RESOURCE_BARRIER b = Tr(target, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        list->ResourceBarrier(1, &b);
        list->SetPipelineState(pso);
        list->SetGraphicsRoot32BitConstants(0, sizeof(WarpConstants) / 4, &wc, 0);
        D3D12_VIEWPORT vp = { 0.0f, 0.0f, (float)tw, (float)th, 0.0f, 1.0f };
        D3D12_RECT sc = { 0, 0, (LONG)tw, (LONG)th };
        list->RSSetViewports(1, &vp);
        list->RSSetScissorRects(1, &sc);
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = Rtv(rtvIndex);
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        list->DrawInstanced(3, 1, 0, 0);
        b = Tr(target, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        list->ResourceBarrier(1, &b);
    }

    // A new frame is about to be shown for the first time: its brightness pyramid (the one before is kept).
    // frameSrv: the frame (in a shader-resource state); linear: 1 for an scRGB frame. The caller has set the
    // descriptor heap, root signature and topology, and sets its own pipeline state, constants and t0 again after.
    void RecordLuma(ID3D12GraphicsCommandList *list, D3D12_GPU_DESCRIPTOR_HANDLE frameSrv, UINT64 frameId, double frameT, bool linear)
    {
        cur = 1 - cur;
        id[cur] = frameId; t[cur] = frameT;
        WarpConstants wc = {};
        wc.texelX = 1.0f / (float)w[0]; wc.texelY = 1.0f / (float)h[0];
        wc.texel2X = 1.0f / (float)srcW; wc.texel2Y = 1.0f / (float)srcH;
        wc.mode = linear ? 1u : 0u;
        list->SetGraphicsRootDescriptorTable(1, frameSrv);
        Pass(list, psoLuma, luma[cur][0], (UINT)(cur * kLevels), w[0], h[0], wc);
        for (int l = 1; l < kLevels; l++)
        {
            wc.texelX = 1.0f / (float)w[l]; wc.texelY = 1.0f / (float)h[l];
            list->SetGraphicsRootDescriptorTable(1, LumaSrv(cur, l - 1));
            Pass(list, psoDown, luma[cur][l], (UINT)(cur * kLevels + l), w[l], h[l], wc);
        }
    }

    // The motion from the frame before to the newest, coarse to fine. Only when a frame is shown moved, and once per
    // pair of frames. Sets t0-t3; the caller sets its own again after.
    // match (1.0.62, FrameWarpPictureMatch): patches compared without their own brightness, and the pair before's motion
    // tried too where that pair ended at this one's older frame.
    void RecordFlow(ID3D12GraphicsCommandList *list, bool match)
    {
        const int top = kLevels - 1;
        const int stop = Last();
        const bool prior = match && outNew != 0 && outNew == id[1 - cur];
        if (prior) list->SetGraphicsRootDescriptorTable(4, FlowSrv());
        // t40: the camera's turn first, in corners of the motion textures drawn over further on (their parts used: 49 x 51, 7 x 8, 27 x 9, 1 x 1)
        const bool cam = match && psoCam && w[1] >= 64 && h[1] >= 64 && w[2] >= 32;
        if (cam)
        {
            static const int lv[5] = { 4, 4, 2, 1, 1 }, to[5] = { 1, 3, 2, 1, 3 }, from[5] = { -1, 1, 3, 2, 1 }, tw[5] = { 49, 7, 27, 27, 1 }, th[5] = { 51, 8, 9, 9, 1 }, md[5] = { 0, 4, 1, 2, 3 };
            for (int i = 0; i < 5; i++)
            {
                WarpConstants wc = {};
                wc.texelX = 1.0f / (float)w[0]; wc.texelY = 1.0f / (float)h[0]; wc.mode = (uint32_t)md[i];
                list->SetGraphicsRootDescriptorTable(1, LumaSrv(cur, lv[i]));
                list->SetGraphicsRootDescriptorTable(2, LumaSrv(1 - cur, lv[i]));
                list->SetGraphicsRootDescriptorTable(3, from[i] < 0 ? LumaSrv(cur, lv[i]) : FlowSrvAt(from[i]));
                Pass(list, psoCam, flow[to[i]], (UINT)(2 * kLevels + to[i]), (UINT)tw[i], (UINT)th[i], wc);
            }
        }
        for (int l = top; l >= stop; l--)
        {
            WarpConstants wc = {};
            wc.texelX = 1.0f / (float)w[l]; wc.texelY = 1.0f / (float)h[l];
            wc.mode = (l < top ? 1u : 0u) | (l == stop ? 2u : 0u) | (prior ? 4u : 0u) | (match ? 8u : 0u) | (!cam ? 0u : l == top ? 16u : 32u);
            if (l < top) { wc.texel2X = 1.0f / (float)w[l + 1]; wc.texel2Y = 1.0f / (float)h[l + 1]; }
            list->SetGraphicsRootDescriptorTable(1, LumaSrv(cur, l));
            list->SetGraphicsRootDescriptorTable(2, LumaSrv(1 - cur, l));
            list->SetGraphicsRootDescriptorTable(3, l < top ? FlowSrvAt(l + 1) : cam ? FlowSrvAt(3) : LumaSrv(cur, l));   // the top level: the camera's turn, or unused
            Pass(list, psoFlow, flow[l], (UINT)(2 * kLevels + l), w[l], h[l], wc);
        }
        {
            WarpConstants wc = {};
            const int o = Out();
            wc.texelX = 1.0f / (float)w[o]; wc.texelY = 1.0f / (float)h[o];
            wc.texel2X = 1.0f / (float)w[stop]; wc.texel2Y = 1.0f / (float)h[stop];
            wc.mode = 1u;
            list->SetGraphicsRootDescriptorTable(1, FlowSrvAt(stop));
            if (prior) list->SetGraphicsRootDescriptorTable(4, FlowSrvAt(stop));   // not the texture being drawn
            Pass(list, psoSmooth, flowOut[o], (UINT)(3 * kLevels + o), w[o], h[o], wc);
        }
        flowNew = id[cur]; flowOld = id[1 - cur]; outNew = id[cur];
    }

    // 1.0.75 test (FrameWarpMeasuredWhereWrong): after RecordFlow, which parts take the measured motion (PSWarpFix), with
    // the game's motion texture of the frame shown (gameSrv). Sets t0-t2; the caller sets its own again after.
    void RecordFix(ID3D12GraphicsCommandList *list, D3D12_GPU_DESCRIPTOR_HANDLE gameSrv)
    {
        if (!FixOk()) return;
        const int prev = fixCur;
        fixCur = 1 - fixCur;
        WarpConstants wc = {};
        wc.texelX = 1.0f / (float)w[Last()]; wc.texelY = 1.0f / (float)h[Last()];
        wc.texel2X = 1.0f / (float)srcW; wc.texel2Y = 1.0f / (float)srcH;
        list->SetGraphicsRootDescriptorTable(1, FlowSrvAt(Last()));
        list->SetGraphicsRootDescriptorTable(2, gameSrv);
        list->SetGraphicsRootDescriptorTable(3, Srv((UINT)(4 * kLevels + 2 * prev)));
        Pass(list, psoFix, fix[fixCur], (UINT)(4 * kLevels + fixCur), w[Last()], h[Last()], wc);
    }

    // 1.0.80 t64: after RecordFix, the motion the flash is moved by for frame `frameId` (PSWarpMix), as large as the game's motion texture
    // gameTex (gameSrv). gen: the generation of those textures. Sets t0 and t1; the caller sets its own again after.
    bool Tex(ID3D12Resource **t, UINT tw, UINT th, UINT rtvIndex, UINT srvIndex, const wchar_t *name)   // a motion texture with its two views, made when first wanted
    {
        D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC rd = {};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width = tw; rd.Height = th; rd.DepthOrArraySize = 1; rd.MipLevels = 1;
        rd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; rd.SampleDesc.Count = 1;
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE cv = {}; cv.Format = rd.Format;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &cv, IID_PPV_ARGS(t)))) { *t = nullptr; return false; }
        (*t)->SetName(name);
        device->CreateRenderTargetView(*t, nullptr, Rtv(rtvIndex));
        D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
        sv.Format = rd.Format; sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sv.Texture2D.MipLevels = 1;
        D3D12_CPU_DESCRIPTOR_HANDLE sh = srvHeap->GetCPUDescriptorHandleForHeapStart();
        sh.ptr += (SIZE_T)(srvBase + srvIndex) * srvStride;
        device->CreateShaderResourceView(*t, &sv, sh);
        return true;
    }
    // the texture the mixed motion of this frame goes to (as large as the game's motion texture), or false
    bool MixTarget(ID3D12Resource *gameTex, UINT64 frameId, UINT gen, UINT &tw, UINT &th)
    {
        if (mixFailed || !gameTex) return false;
        const D3D12_RESOURCE_DESC gd = gameTex->GetDesc();
        for (int i = 0; i < 2; i++)                      // (nothing drawn has read these two views before they are made)
            if (!mix[i] && !Tex(&mix[i], (UINT)gd.Width, gd.Height, (UINT)(4 * kLevels + 3 + i), (UINT)(4 * kLevels + 4 + i), L"BFI frame warp: the game's motion with the measured motion in it")) { mixFailed = true; return false; }
        const D3D12_RESOURCE_DESC md = mix[0]->GetDesc();
        if (gen != mixGen) { mixGen = gen; mixId[0] = 0; mixId[1] = 0; }
        if (mixId[mixCur] != frameId) mixCur = 1 - mixCur;
        mixId[mixCur] = 0;
        tw = (UINT)md.Width; th = md.Height;
        return md.Width == gd.Width && md.Height == gd.Height;   // the game's motion at another size: read as it is
    }
    void RecordMix(ID3D12GraphicsCommandList *list, D3D12_GPU_DESCRIPTOR_HANDLE gameSrv, ID3D12Resource *gameTex, UINT64 frameId, UINT gen)
    {
        UINT tw = 0, th = 0;
        if (!FixOk() || !psoMix || !MixTarget(gameTex, frameId, gen, tw, th)) return;
        WarpConstants wc = {};
        wc.texelX = 1.0f / (float)tw; wc.texelY = 1.0f / (float)th;
        list->SetGraphicsRootDescriptorTable(1, gameSrv);
        list->SetGraphicsRootDescriptorTable(2, FixSrv());
        Pass(list, psoMix, mix[mixCur], (UINT)(4 * kLevels + 3 + mixCur), tw, th, wc);
        mixId[mixCur] = frameId;
    }
    // 1.0.80 t65: the same with vectors made from the camera, for frame idNew with the one shown before it: the motion of what moves by itself
    // (PSWarpOwn*). frame, gameSrv: this frame and its motion texture; frameOld, gameOld the ones before. Sets t0-t3; the caller sets its own again after.
    bool OwnOk() const { return ok && psoOwn[4] && !ownFailed; }
    bool OwnMade(UINT64 idNew, UINT64 idOld) const { return idNew == ownNew && idOld == ownOld; }
    static UINT OwnSrv(int set, int l) { return (UINT)(4 * kLevels + 6 + set * kLevels + l); }
    static UINT OwnRtv(int set, int l) { return (UINT)(4 * kLevels + 5 + set * kLevels + l); }
    void RecordOwn(ID3D12GraphicsCommandList *list, D3D12_GPU_DESCRIPTOR_HANDLE frame, D3D12_GPU_DESCRIPTOR_HANDLE gameSrv, D3D12_GPU_DESCRIPTOR_HANDLE frameOld, D3D12_GPU_DESCRIPTOR_HANDLE gameOld,
                   ID3D12Resource *gameTex, UINT64 idNew, UINT64 idOld, UINT gen, bool linear)
    {
        UINT tw = 0, th = 0;
        if (!OwnOk() || !MixTarget(gameTex, idNew, gen, tw, th)) return;
        for (int l = 0; l < kLevels; l++)
            for (int k = 0; k < 4; k++)
            {
                ID3D12Resource **t = k < 2 ? &ownL[k][l] : k == 2 ? &ownF[l] : &ownE[l];
                if (!*t && !Tex(t, w[l], h[l], OwnRtv(k, l), OwnSrv(k, l), L"BFI frame warp: what moves by itself")) { ownFailed = true; return; }
            }
        if (gen != ownGen) { ownGen = gen; ownId[0] = ownId[1] = 0; }
        auto pyramid = [&](int k, D3D12_GPU_DESCRIPTOR_HANDLE f, D3D12_GPU_DESCRIPTOR_HANDLE g, UINT64 id)
        {
            WarpConstants wc = {};
            wc.texelX = 1.0f / (float)w[0]; wc.texelY = 1.0f / (float)h[0]; wc.texel2X = 1.0f / (float)srcW; wc.texel2Y = 1.0f / (float)srcH; wc.mode = linear ? 1u : 0u;
            list->SetGraphicsRootDescriptorTable(1, f);
            list->SetGraphicsRootDescriptorTable(2, g);
            Pass(list, psoOwn[0], ownL[k][0], OwnRtv(k, 0), w[0], h[0], wc);
            wc.mode = 0;
            for (int l = 1; l < kLevels; l++)
            {
                wc.texelX = 1.0f / (float)w[l]; wc.texelY = 1.0f / (float)h[l];
                list->SetGraphicsRootDescriptorTable(1, Srv(OwnSrv(k, l - 1)));
                Pass(list, psoOwn[1], ownL[k][l], OwnRtv(k, l), w[l], h[l], wc);
            }
            ownId[k] = id;
        };
        if (ownId[ownCur] != idOld)
        {
            if (ownId[1 - ownCur] == idOld) ownCur = 1 - ownCur;
            else pyramid(ownCur, frameOld, gameOld, idOld);
        }
        const int old = ownCur; ownCur = 1 - ownCur;
        if (ownId[ownCur] != idNew) pyramid(ownCur, frame, gameSrv, idNew);
        const uint32_t apart = (uint32_t)(idNew > idOld ? std::min<UINT64>(idNew - idOld, 15) : 1) << 8;
        for (int l = kLevels - 1; l >= Last(); l--)
        {
            WarpConstants wc = {};
            wc.texelX = 1.0f / (float)w[l]; wc.texelY = 1.0f / (float)h[l]; wc.texel2X = 1.0f / (float)tw; wc.texel2Y = 1.0f / (float)th;
            wc.mode = (l < kLevels - 1 ? 1u : 0u) | (l == Last() ? 2u : 0u) | apart;
            list->SetGraphicsRootDescriptorTable(1, Srv(OwnSrv(ownCur, l)));
            list->SetGraphicsRootDescriptorTable(2, Srv(OwnSrv(old, l)));
            list->SetGraphicsRootDescriptorTable(3, Srv(l < kLevels - 1 ? OwnSrv(2, l + 1) : OwnSrv(old, l)));
            list->SetGraphicsRootDescriptorTable(4, gameSrv);
            Pass(list, psoOwn[2], ownF[l], OwnRtv(2, l), w[l], h[l], wc);
            // t66: and made to agree with what is around it, there and back (an even number: the answer ends in ownF)
            for (int k = 0; k < (l == Last() ? 4 : 2); k++)
            {
                wc.mode = l == Last() ? (uint32_t)k : 1u;
                list->SetGraphicsRootDescriptorTable(3, Srv(OwnSrv(k & 1 ? 3 : 2, l)));
                Pass(list, psoOwn[4], k & 1 ? ownF[l] : ownE[l], OwnRtv(k & 1 ? 2 : 3, l), w[l], h[l], wc);
            }
        }
        WarpConstants wc = {};
        wc.texelX = 1.0f / (float)tw; wc.texelY = 1.0f / (float)th; wc.mode = apart;
        list->SetGraphicsRootDescriptorTable(1, gameSrv);
        list->SetGraphicsRootDescriptorTable(2, Srv(OwnSrv(2, Last())));
        list->SetGraphicsRootDescriptorTable(3, Srv(OwnSrv(ownCur, 0)));
        list->SetGraphicsRootDescriptorTable(4, Srv(OwnSrv(old, 0)));
        Pass(list, psoOwn[3], mix[mixCur], (UINT)(4 * kLevels + 3 + mixCur), tw, th, wc);
        mixId[mixCur] = idNew; ownNew = idNew; ownOld = idOld;
    }
    // that texture's view, if it was made for this frame (else the one passed in stays)
    void MixFor(UINT64 frameId, UINT gen, D3D12_GPU_DESCRIPTOR_HANDLE &srv) const
    {
        for (int i = 0; i < 2; i++) if (mix[i] && frameId && mixId[i] == frameId && mixGen == gen) srv = Srv((UINT)(4 * kLevels + 4 + i));
    }

    // 1.0.77 test (FrameWarpKeepShadows): the light on moving ground (PSWarpShade) from this frame, the game's motion texture for it and
    // the frame shown before. Sets t0-t2; the caller sets its own again after.
    void RecordShade(ID3D12GraphicsCommandList *list, D3D12_GPU_DESCRIPTOR_HANDLE frame, D3D12_GPU_DESCRIPTOR_HANDLE gameSrv, D3D12_GPU_DESCRIPTOR_HANDLE before,
                     UINT64 idNew, UINT64 idOld, float framesApart, bool pq, bool layer)
    {
        if (!ShadeOk()) return;
        WarpConstants wc = {};
        wc.texelX = 1.0f / (float)shW; wc.texelY = 1.0f / (float)shH;
        wc.texel2X = 1.0f / (float)srcW; wc.texel2Y = 1.0f / (float)srcH;
        wc.mode = (pq ? 1u : 0u) | (layer ? 2u : 0u) | (uint32_t)(framesApart * 256.0f + 0.5f) << 8;
        list->SetGraphicsRootDescriptorTable(1, frame);
        list->SetGraphicsRootDescriptorTable(2, gameSrv);
        list->SetGraphicsRootDescriptorTable(3, before);
        Pass(list, psoShade, shade, (UINT)(4 * kLevels + 2), shW, shH, wc);
        shadeNew = idNew; shadeOld = idOld;
    }
};
