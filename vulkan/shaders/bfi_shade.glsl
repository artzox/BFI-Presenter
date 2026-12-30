// BFI per-pixel work, shared by bfi.frag (graphics queue) and bfi.comp (realtime compute queue).

// Split comparison: the newest game frame, for the side without BFI (set 1).
layout(set = 1, binding = 0) uniform sampler2D srcNew;

// Frame warp (set 2, see warp.comp and dx/bfi_warp.h): the measured motion, the game frame shown before this one, and
// this frame again with a linear sampler (src samples nearest).
layout(set = 2, binding = 0) uniform sampler2D flowTex;   // xy = how far the picture moved since the frame before (uv), z = confidence
layout(set = 2, binding = 1) uniform sampler2D srcPrev;
layout(set = 2, binding = 2) uniform sampler2D srcLin;
layout(set = 2, binding = 3) uniform sampler2D gameFlow;   // the game's own motion for this frame (gameflow.comp), half size
// FrameWarpStillBeforeEffects (1.0.48, as DX; flags & 16384): the frames from before ReShade's effects, where what stands
// still is found (a CRT shader's blur and glow over a HUD made it look as if it moved). Otherwise the stage frames.
layout(set = 2, binding = 4) uniform sampler2D preCur;
layout(set = 2, binding = 5) uniform sampler2D prePrev;
// Frame interpolation (1.0.54 test, flags & 131072): the newer frame's motion pushed forward to the moment shown
// (ipsplat.comp, same size as gameFlow): z = 1 the newer frame shows it, z = 0.25 the frame before (with the
// background's motion), z = 0 not known (the search below is used).
layout(set = 2, binding = 6) uniform sampler2D ipFlow;
int gIpDbg = 0;   // FrameWarpInterpolateDebug (flags & 262144): 1 pushed forward won, 2 frame before (pushed forward), 3 nothing valid, 4 the search won
// CRT hand-off (CrtStandaloneHandoff, 1.0.54 test; flags & 524288): CRT-Standalone's pattern and the passes after it,
// drawn by the presenter after frame warp (bfi_crt_vk.h: crtwarp.comp, then crt.hlsl) -- the picture shown instead of Fetch
layout(set = 2, binding = 7) uniform sampler2D crtFinal;
layout(set = 2, binding = 8) uniform sampler2D fixTex;   // 1.0.75 test, FrameWarpMeasuredWhereWrong (measfix.comp): xy measured motion, z how much, w the farther thing's nearness
layout(set = 2, binding = 9) uniform sampler2D shadeMap;   // 1.0.77 test, FrameWarpKeepShadows (shademap.comp)
vec2 gSrcPos = vec2(0.0);   // where the pixel shown was taken from in the game's frame (pixels): the CRT pattern's halation
                            // and glow are read there, its mask and scanlines at the screen's pixel
// 1.0.49 (as DX): and, while ReShade's window is open (flags & 32768), where it stands still in the finished frames too
// -- ReShade's window, drawn after the effects, is only in those (it was moved with the scene in 1.0.48).
bool gStillPre = false;
vec3 StillCur(ivec2 q) { return gStillPre ? texelFetch(preCur, q, 0).rgb : texelFetch(src, q, 0).rgb; }
vec3 StillPrev(ivec2 q) { return gStillPre ? texelFetch(prePrev, q, 0).rgb : texelFetch(srcPrev, q, 0).rgb; }
vec3 StillPrevAt(vec2 uv) { return gStillPre ? textureLod(prePrev, uv, 0.0).rgb : textureLod(srcPrev, uv, 0.0).rgb; }

// The game's own motion (as dx/bfi_presenter.cpp, WarpShiftGame): the place the output pixel comes from is found in up
// to three steps along the motion, and each step checked -- does the point found really move onto this pixel? Of the
// steps that do, the nearest point wins; where none does, the background's motion (the farthest point) fills it.
// With frame generation, the vectors are read warpLag shown frames further along each point's motion.
// 1.0.75 test (FrameWarpMeasuredWhereWrong, warpSrc & 1024): where the game's motion doesn't fit what moves on the
// screen, the measured motion replaces it -- decided once per pair of frames in its own pass (measfix.comp: a thing in
// front of what is behind it whose game motion and measured motion disagree, faded in and out over frames). Here the map
// is read smoothly (no cells), and only pixels clearly nearer than what lies behind (their own depth) take it, so the
// switch follows the outline in the game's depth. t5 decided per pixel (speckled), t6 per cell (blocks).
vec4 GameFlowRaw(vec2 uv)
{
    ivec2 s = textureSize(gameFlow, 0);
    return texelFetch(gameFlow, clamp(ivec2(uv * vec2(s)), ivec2(0), s - 1), 0);
}
vec4 GameFlow(vec2 uv)
{
    vec4 g = GameFlowRaw(uv);
    if ((pc.warpSrc & 1024u) == 0u || g.w < -0.5) return g;
    vec4 m = textureLod(fixTex, uv, 0.0);
    if (!(m.z > 0.02)) return g;
    ivec2 fs = textureSize(fixTex, 0);
    float far = texelFetch(fixTex, clamp(ivec2(uv * vec2(fs)), ivec2(0), fs - 1), 0).w;
    float k = min(m.z, 1.0) * (far > 0.0 ? smoothstep(1.1, 1.3, g.w / far) : 1.0);
    if (k <= 0.0) return g;
    return vec4(mix(g.z > 0.5 ? g.xy : vec2(0.0), m.xy, k), max(g.z, 1.0), g.w);
}
bool gContact = false;    // 1.0.76 t26 (warpSrc & 2048): uncovered next to something not clearly in front -- kept in place
bool gUncov = false;      // FrameWarpInterpolateDebug without splat (1.0.56): not found in the newer frame
bool gFromPrev = false;   // interpolation (flags & 65536, as DX 1.0.51): this pixel is taken from the frame before (srcPrev)
vec2 WarpShiftGame(vec2 uv)
{
    gFromPrev = false;
    gUncov = false;
    gIpDbg = 0;
    vec2 osz = vec2(textureSize(src, 0));
    float L = pc.warp - pc.warpLag;
    // Candidates for where this pixel comes from: three steps of the search along the motion, and (s3, frame
    // interpolation with flags & 131072) the motion pushed forward to the moment shown at this place and the four places
    // around it (ipsplat.comp). Each is checked the same way -- does the point it leads to really move onto this pixel?
    // -- and the nearest that does wins. s1-s2 took the pushed-forward motion as it was: its texels are half the
    // frame's size and the nearest point won the whole texel, so in fine detail with gaps (hair against the sky as the
    // camera turns) blocks of the background moved with the character.
    vec2 m[8];
    int n = 3;
    float mk[3];                                          // and how much each kept up: a filled gap goes by its own motion's (1.0.79)
    vec4 mg = GameFlow(uv);      m[0] = mg.xy; mk[0] = clamp(mg.z - 1.0, 0.0, 1.0);
    mg = GameFlow(uv - m[0] * L); m[1] = mg.xy; mk[1] = clamp(mg.z - 1.0, 0.0, 1.0);
    mg = GameFlow(uv - m[1] * L); m[2] = mg.xy; mk[2] = clamp(mg.z - 1.0, 0.0, 1.0);
    vec4 sp = vec4(0.0);
    if ((pc.flags & 131072u) != 0u)
    {
        ivec2 isz = textureSize(ipFlow, 0);
        ivec2 c = clamp(ivec2(uv * vec2(isz)), ivec2(0), isz - 1);
        sp = texelFetch(ipFlow, c, 0);
        const ivec2 o[5] = ivec2[5](ivec2(0, 0), ivec2(1, 0), ivec2(-1, 0), ivec2(0, 1), ivec2(0, -1));
        for (int j = 0; j < 5; j++)
        {
            vec4 t = texelFetch(ipFlow, clamp(c + o[j], ivec2(0), isz - 1), 0);
            if (t.z > 0.75) m[n++] = t.xy;
        }
    }
    vec2 best = vec2(0.0), back = vec2(0.0), backOwn = vec2(0.0);
    float bestNear = -1.0, backNear = 2.0, bestK = 1.0, backK = 1.0;
    int bestI = -1;
    float bestFit = 1e9;
    for (int i = 0; i < n; i++)
    {
        vec4 g = GameFlow(uv - m[i] * L);
        if (g.z < 0.5) continue;
        // t29 (warpSrc & 2048): the fit allows 15% of the move as well -- fast ground seen in perspective changes its motion
        // along the move itself (the road near the bottom of the screen), so a fixed 2 pixels found none of it at speed and the
        // whole band was filled from the frame before (copies of the car's underside in it)
        // t33: back to t29 -- an equal fit (t30-t32 kept it apart as a fallback, on a wrong lead: the speckles in DX were the
        // HUD mask's; in DriveClub the HUD grew less steady)
        float tol = (pc.warpSrc & 2048u) != 0u ? max(2.0, 0.15 * length(m[i] * abs(L) * osz)) : 2.0;
        // 1.0.79: the nearest wins only where it is clearly nearer (3%); on one surface (a wall, a road) the guess that fits best --
        // the nearest of them could be up to 15% of the move off
        float fit = length((g.xy - m[i]) * abs(L) * osz);
        if (fit < tol && (g.w > bestNear * 1.03 || (g.w > bestNear * 0.97 && fit < bestFit)))
        { bestNear = g.w; best = m[i]; bestK = clamp(g.z - 1.0, 0.0, 1.0); bestI = i; bestFit = fit; }
        if (i < 3 && g.w < backNear) { backNear = g.w; back = m[i]; backOwn = g.xy; backK = mk[i]; }
    }
    gUncov = bestNear < 0.0;
    // 1.0.76 t26 (warpSrc & 2048, FrameWarpContactEdges): uncovered, and the farthest point the search lands on is not clearly
    // (3%) farther than this pixel -- not a background coming out from behind something, but ground coming out from under
    // a car or a foot (same depth at the contact): the point it lands on is the thing itself, copied down the road. Kept
    // in place instead (the ground stands still in that strip, as without frame warp).
    gContact = false;
    // t27: not with interpolation (the newer frame shows that ground: its own fill is right -- t26 froze a band across the
    // whole road there), and only where the point landed on moves clearly slower than this pixel (an object riding along with
    // the camera, the car); plain road the search missed (same depth, same motion) keeps the usual fill.
    if ((pc.warpSrc & 2048u) != 0u && (pc.flags & 65536u) == 0u && bestNear < 0.0 && backNear <= 1.0)
    {
        vec4 o = GameFlowRaw(uv);
        // 1.0.77 (as DX): the ground gets nearer row by row -- compared where it meets the thing, not here (a fixed 3% left a dark
        // copy of a car's lower edge a few rows down)
        float ahead = GameFlowRaw(uv + m[0] * L).w;
        float atEdge = o.w - clamp(ahead - o.w, 0.0, 0.25 * o.w);
        if (o.w > -0.5 && backNear > atEdge * 0.97 && length(backOwn * osz) < 0.5 * length(o.xy * osz)) { gContact = true; return vec2(0.0); }
    }
    if ((pc.flags & 131072u) != 0u) gIpDbg = bestI >= 3 ? 1 : bestI >= 0 ? 4 : (sp.z > 0.1 && sp.z < 0.75) ? 2 : 3;
    // Interpolated (warp = -(1 - f)): what the newer frame doesn't show here is about to be covered in it -- the frame before
    // still shows it, moved on by f along the background's own motion (pushed forward: the farthest point landed nearby,
    // which also covers a band wider than the search reaches).
    if ((pc.flags & 65536u) != 0u && bestNear < 0.0 && (pc.flags & 131072u) != 0u && sp.z > 0.1 && sp.z < 0.75)
    {
        gFromPrev = true;
        return clamp(sp.xy * (1.0 + pc.warp), -0.08, 0.08);
    }
    if ((pc.flags & 65536u) != 0u && bestNear < 0.0 && backNear <= 1.0)
    {
        gFromPrev = true;
        return clamp(backOwn * (1.0 + pc.warp), -0.08, 0.08);
    }
    if (bestNear < 0.0) { best = backNear <= 1.0 ? back : vec2(0.0); bestK = backK; }
    // Up to the rendered frame the motion is known (a generated frame); past it, it's a guess that it carries on: that part
    // eases off as the motion slows (flags & 2048), so a camera coming to a stop isn't pushed past where it stops (as DX ep9).
    float known = clamp(pc.warpLag, 0.0, pc.warp);
    // its strength (FrameWarpGameMotionEaseStrength, 1.0.49): flags bits 24-31, in 64ths (64 = 1, as before 1.0.49)
    float e = float(pc.flags >> 24) / 64.0;
    float k = ((pc.flags & 2048u) != 0u && e > 0.001) ? pow(max(bestK, 0.0), e) : 1.0;
    return clamp(best * (known + (pc.warp - known) * k), -0.08, 0.08);
}

// How far back along its motion the picture shown at uv is taken from, in uv (read where the picture comes from, so a
// moving area's own motion is used); at most 8% of the screen.
vec2 WarpShift(vec2 uv)
{
    if ((pc.warpSrc & 255u) != 0u) return WarpShiftGame(uv);
    vec4 f = textureLod(flowTex, uv, 0.0);
    vec2 d = f.xy * (f.z * pc.warp);
    f = textureLod(flowTex, uv - d, 0.0);
    return clamp(f.xy * (f.z * pc.warp), -0.08, 0.08);
}
// A pixel that is the same in this frame and the one shown before it.
bool Unchanged(ivec2 q, ivec2 size)
{
    if (q.x < 0 || q.y < 0 || q.x >= size.x || q.y >= size.y) return true;
    vec3 a = StillCur(q), b = StillPrev(q);
    vec3 tol = (pc.flags & 1024u) != 0u ? 0.002 * (0.1 + max(abs(a), abs(b))) : vec3(0.0016);
    return all(lessThanEqual(abs(a - b), tol));
}
// Does the pixel stand still on the screen (a HUD, text, a crosshair) rather than move with the scene? (As in DX.)
bool StillIn(ivec2 q, vec2 size)
{
    ivec2 isz = ivec2(size);
    if (!Unchanged(q, isz)) return false;
    // (as DX: no 5-of-8 shortcut since 1.0.46 -- a clear sky stood still with a tree's outline against it; and since
    // 1.0.47 a flat area only where it is exactly the same around it, as a HUD is -- patches of soft clouds were held)
    vec3 a0 = StillCur(q);
    {   // (as DX, t64: the motion asked first, it settles most)
        vec2 c = vec2(q) + 0.5;
        vec4 f = (pc.warpSrc & 255u) != 0u ? textureLod(gameFlow, c / size, 0.0) : textureLod(flowTex, c / size, 0.0);
        vec2 step = f.xy * size * ((pc.warpSrc & 255u) != 0u ? min(f.z, 1.0) * pc.warpPrevN : f.z);
        if (dot(step, step) >= 2.25)
        {
            vec3 d = abs(a0 - StillPrevAt((c - step) / size));
            float lim = (pc.flags & 1024u) != 0u ? 0.04 * (0.1 + max(max(a0.r, a0.g), a0.b)) : 0.04;
            if (!(max(max(d.r, d.g), d.b) > lim)) return false;
        }
    }
    float lc = (pc.flags & 1024u) != 0u ? 0.06 * (0.1 + max(max(a0.r, a0.g), a0.b)) : 0.03;
    int n = 0;
    float con = 0.0;
    for (int y = -1; y <= 1; y++)
        for (int x = -1; x <= 1; x++)
            if (x != 0 || y != 0)
            {
                ivec2 nq = clamp(q + ivec2(x, y), ivec2(0), isz - 1);
                if (Unchanged(q + ivec2(x, y), isz)) n++;
                vec3 e = abs(StillCur(nq) - a0);
                con = max(con, max(max(e.r, e.g), e.b));
            }
    if (n < 1) return false;
    if (con < lc)
        for (int y = -1; y <= 1; y++)
            for (int x = -1; x <= 1; x++)
            {
                ivec2 nq = clamp(q + ivec2(x, y), ivec2(0), isz - 1);
                if (any(notEqual(StillCur(nq), StillPrev(nq)))) return false;
            }
    return true;
}
bool Still(ivec2 q, vec2 size)
{
    gStillPre = (pc.flags & 16384u) != 0u;
    bool r = StillIn(q, size);
    gStillPre = false;
    if (r || (pc.flags & 16384u) == 0u || (pc.flags & 32768u) == 0u) return r;
    return StillIn(q, size);   // ReShade's window open (flags & 32768): the finished frames too
}
// The screen-edge strip of a moved flash (FrameWarpEdge; as DX): mirrored at the edge (flags & 4096), or the move
// eased off over a band three moves wide on the side the picture comes in from (flags & 8192).
vec2 EdgeMirror(vec2 p, vec2 size)
{
    p = mix(p, 1.0 - p, lessThan(p, vec2(0.5)));
    return mix(p, 2.0 * size - 1.0 - p, greaterThan(p, size - 0.5));
}
vec2 EdgeFade(vec2 cp, vec2 d, vec2 size)
{
    vec2 dist = mix(size - cp, cp, greaterThan(d, vec2(0.0)));
    vec2 band = 3.0 * abs(d);
    vec2 k = mix(vec2(1.0), clamp(dist / max(band, vec2(0.5)), 0.0, 1.0), greaterThan(band, vec2(0.5)));
    return d * k;
}
// The game's frame moved ahead (Catmull-Rom, 9 bilinear taps). False = show the pixel as rendered.
// 1.0.77, ReShade's window open (flags & 16777216; as DX): preCur / prePrev are the frames right before it was drawn on them.
// Where the finished frame differs, it is a window: never moved; reach > 0: or one this near.
bool RsWindow(vec2 p, float reach)
{
    if ((pc.flags & 16777216u) == 0u) return false;
    ivec2 sz = textureSize(src, 0);
    for (int i = 0; i < (reach > 0.0 ? 5 : 1); i++)
    {
        vec2 o = i == 0 ? vec2(0.0) : vec2((i & 1) != 0 ? -reach : reach, i < 3 ? -reach : reach);
        ivec2 q = clamp(ivec2(p + o), ivec2(0), sz - 1);
        if (any(greaterThan(abs(texelFetch(src, q, 0).rgb - texelFetch(preCur, q, 0).rgb), vec3(0.0005)))) return true;
    }
    return false;
}
bool InOsd(vec2 p)                                        // common/bfi_osdrect.h
{
    uvec4 r = uvec4(pc.osdA & 2047u, pc.osdA >> 11 & 2047u, pc.osdB & 2047u, pc.osdB >> 11 & 2047u) * 4u;
    if (r.z != 0u && all(greaterThanEqual(p, vec2(r.xy))) && all(lessThan(p, vec2(r.zw)))) return true;
    uint w = (pc.osdB >> 22) * 8u;                        // ReShade's own display: from a corner so far in
    if (w == 0u) return false;
    vec2 size = vec2(textureSize(src, 0)), q = vec2((pc.osdA & 4194304u) != 0u ? size.x - p.x : p.x, (pc.osdA & 8388608u) != 0u ? size.y - p.y : p.y);
    return q.x <= float(w) && q.y <= float((pc.osdA >> 24) * 8u);
}
// ---- 1.0.80, interpolation from both frames (warpSrc & 16384; as DX, IpBoth): ippick.comp has found where each place's thing is in the two
// frames; here the picture is taken from them, both mixed by time or the one that shows it.
vec3 PicCR(sampler2D t, vec2 p, vec2 inv)
{
    vec2 tc = floor(p - 0.5) + 0.5, f = p - tc;
    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)), w1 = 1.0 + f * f * (-2.5 + 1.5 * f), w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w3 = f * f * (-0.5 + 0.5 * f), w12 = w1 + w2;
    vec2 t0 = (tc - 1.0) * inv, t3 = (tc + 2.0) * inv, t12 = (tc + w2 / w12) * inv;
    // (without its four corners, worth 1 % at most)
    vec3 c = textureLod(t, vec2(t12.x, t0.y), 0.0).rgb * (w12.x * w0.y) + textureLod(t, vec2(t0.x, t12.y), 0.0).rgb * (w0.x * w12.y) +
             textureLod(t, t12, 0.0).rgb * (w12.x * w12.y) + textureLod(t, vec2(t3.x, t12.y), 0.0).rgb * (w3.x * w12.y) +
             textureLod(t, vec2(t12.x, t3.y), 0.0).rgb * (w12.x * w3.y);
    return c / (w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y);
}
// A menu, or anything else that stands still in both frames, here and all around: 0 no, 1 the same but nothing to see there, 2 the same
int SameAt(vec2 p, vec2 size)
{
    ivec2 q = ivec2(p), top = ivec2(size) - 1;
    float k = size.y / 1080.0;
    vec3 lo = vec3(1e9), hi = vec3(-1e9);
    for (int i = 0; i < 17; i++)
    {
        int s = i <= 8 ? int(3.0 * k + 0.5) : int(10.0 * k + 0.5), j = (i - 1) & 7;
        ivec2 o = i == 0 ? ivec2(0) : ivec2(j == 0 || j == 1 || j == 7 ? s : j >= 3 && j <= 5 ? -s : 0, j >= 1 && j <= 3 ? s : j >= 5 ? -s : 0);
        ivec2 t = clamp(q + o, ivec2(0), top);
        vec3 a = texelFetch(src, t, 0).rgb, d = abs(a - texelFetch(srcPrev, t, 0).rgb);
        if (max(max(d.r, d.g), d.b) > ((pc.flags & 1024u) != 0u ? 0.012 * (0.05 + max(max(a.r, a.g), a.b)) : 0.0025)) return 0;
        lo = min(lo, a); hi = max(hi, a);
    }
    hi -= lo;
    return max(max(hi.r, hi.g), hi.b) > ((pc.flags & 1024u) != 0u ? 0.03 * (0.05 + max(max(lo.r, lo.g), lo.b)) : 0.02) ? 2 : 1;
}
bool MenuFrom(vec2 cp, vec2 p, vec2 size)                  // nothing to see here, but something else that stands still would be drawn
{
    vec3 a = texelFetch(src, ivec2(cp), 0).rgb, d = abs(a - textureLod(srcLin, clamp(p / size, 0.0, 1.0), 0.0).rgb);
    return max(max(d.r, d.g), d.b) > ((pc.flags & 1024u) != 0u ? 0.03 * (0.05 + max(max(a.r, a.g), a.b)) : 0.008) && SameAt(p, size) > 0;
}
bool MenuHere(vec2 cp, vec2 p, vec2 size) { int a = SameAt(cp, size); return a == 2 || (a == 1 && MenuFrom(cp, p, size)); }
// t42 (as DX): one decision at odds with all those around it was drawn as a speck, and each of them as a hard block
vec4 IpAnswer(ivec2 q) { vec4 t = texelFetch(ipFlow, q, 0); if (t.z > 7.5) t.z -= 8.0; return t; }   // (t61: 8 on top: something here may stand still)
bool IpSame(vec4 a, vec4 b, vec2 size) { return floor(a.z) == floor(b.z) && length((a.xy - b.xy) * size) < size.y / 1080.0; }
// t44 (as DX): false where what it would be taken from is HUD -- something that stands still on the screen while the scene moves
// t45: a light test of its own, as DX
bool IpHud(vec2 p, vec2 m, vec2 size)
{
    vec2 q = clamp(p, vec2(0.5), size - 0.5);
    if (texelFetch(ipFlow, ivec2(q * vec2(textureSize(ipFlow, 0)) / size), 0).z < 7.5) return false;   // t61: the search noted that nothing does
    if (GameFlowRaw(q / size).w < -0.5) return true;       // t49: the HUD capture's (it stands where it stood: for the frame before too)
    ivec2 i = ivec2(q);
    gStillPre = (pc.flags & 16384u) != 0u;
    vec3 a = StillCur(i);
    float tol = (pc.flags & 1024u) != 0u ? 0.002 * (0.1 + max(max(a.r, a.g), a.b)) : 0.0016;
    bool r = false;
    if (all(lessThanEqual(abs(a - StillPrev(i)), vec3(tol))))
    {
        vec3 d = abs(a - StillPrevAt((q - m) / size)), e = abs(a - StillCur(ivec2(clamp(q + m, vec2(0.5), size - 0.5))));
        float lim = (pc.flags & 1024u) != 0u ? 0.04 * (0.1 + max(max(a.r, a.g), a.b)) : 0.04;
        if (min(max(max(d.r, d.g), d.b), max(max(e.r, e.g), e.b)) > lim)
        {
            const ivec2 o[4] = ivec2[4](ivec2(1, 0), ivec2(-1, 0), ivec2(0, 1), ivec2(0, -1));
            for (int n = 0; n < 4 && !r; n++) { ivec2 j = clamp(i + o[n], ivec2(0), ivec2(size) - 1); if (all(lessThanEqual(abs(StillCur(j) - StillPrev(j)), vec3(tol)))) r = true; }
        }
    }
    gStillPre = false;
    return r;
}
vec3 IpPic(bool newer, vec2 p, vec2 inv)
{
    // t60 (as DX): under ReShade's window the scene comes from the frame without it, as in a moved flash
    if (RsWindow(p, 2.0)) return newer ? textureLod(preCur, p * inv, 0.0).rgb : textureLod(prePrev, p * inv, 0.0).rgb;
    return newer ? PicCR(srcLin, p, inv) : PicCR(srcPrev, p, inv);
}
// (t61, as DX: what fetches the picture stands here once, and IpBoth calls it from one place)
bool IpTake(vec4 p, vec2 cp, vec2 size, out vec3 c)
{
    const float f = 1.0 + pc.warp, g = -pc.warp;
    const bool older = p.z > 1.5, moves = length(p.xy * size) > 1.5;
    c = vec3(0.0);
    float w = 0.0;
    for (int k = 0; k < 2; k++)                            // the newer frame, the one before
    {
        // (Keep shadows with the object goes by the newer frame)
        if (k == 0 ? older : (p.z > 0.5 && !older) || (w > 0.0 && (pc.warpSrc & 8192u) != 0u)) continue;
        const vec2 q = k == 0 ? cp + p.xy * g * size : cp - p.xy * f * size;
        if (InOsd(q)) continue;                            // t59: nor from the BFI OSD
        if (moves) { if (IpHud(q, p.xy * size, size)) continue; }
        const float a = k == 0 ? f : g;
        c += IpPic(k == 0, q, 1.0 / size) * a; w += a;
    }
    if (w <= 0.0) return false;
    c /= w;
    if (p.z > 0.5)                                         // one frame alone: as bright as the mix beside it
        c = pc.outType == 2u ? max(c + (older ? f : -(1.0 - f)) * p.w, 0.0) : c * (older ? 1.0 + f * p.w : (1.0 + f * p.w) / (1.0 + p.w));
    return true;
}
bool IpBoth(vec2 cp, vec2 size, out vec3 c)
{
    c = vec3(0.0);
    float f = 1.0 + pc.warp, g = -pc.warp;
    ivec2 is = textureSize(ipFlow, 0);
    vec4 p = IpAnswer(clamp(ivec2(cp / size * vec2(is)), ivec2(0), is - 1));
    if (p.z > 2.5) return false;
    vec2 q = cp / size * vec2(is) - 0.5, t2 = fract(q);
    ivec2 q0 = ivec2(floor(q)), hi = is - 1;
    vec2 pn = cp + p.xy * g * size, po = cp - p.xy * f * size;
    int a = SameAt(cp, size);
    if (a == 2 || (a == 1 && ((p.z < 1.5 && MenuFrom(cp, pn, size)) || ((p.z < 0.5 || p.z > 1.5) && MenuFrom(cp, po, size))))) return false;
    bool older = p.z > 1.5;
    gSrcPos = older ? po : pn;
    // (ipclean.comp has replaced the ones at odds with their neighbours; mixed between the four nearest where they differ)
    ivec2 nr = ivec2(t2.x < 0.5 ? 0 : 1, t2.y < 0.5 ? 0 : 1);
    vec4 e[4]; float wt[4]; float sum = 0.0;
    e[0] = p; wt[0] = (nr.x != 0 ? t2.x : 1.0 - t2.x) * (nr.y != 0 ? t2.y : 1.0 - t2.y);
    for (int j = 1; j < 4; j++)
    {
        ivec2 o = ivec2(nr.x ^ (j & 1), nr.y ^ (j >> 1));
        wt[j] = (o.x != 0 ? t2.x : 1.0 - t2.x) * (o.y != 0 ? t2.y : 1.0 - t2.y);
        e[j] = IpAnswer(clamp(q0 + o, ivec2(0), hi));
        if (IpSame(e[j], p, size)) { wt[0] += wt[j]; wt[j] = 0.0; }
        else if (e[j].z > 2.5 || wt[j] <= 0.02) wt[j] = 0.0;
    }
    c = vec3(0.0);
    for (int n = 0; n < 4; n++)
        if (wt[n] > 0.0) { vec3 t; if (IpTake(e[n], cp, size, t)) { c += t * wt[n]; sum += wt[n]; } }
    if (sum < 0.02) return false;                         // the scene here is under the HUD wherever it could come from: as rendered
    c /= sum;
    gFromPrev = older;
    if ((pc.flags & 262144u) != 0u && p.z > 0.5) c = mix(c, fract(p.z) > 0.1 ? vec3(1.0, 1.0, 0.0) : older ? vec3(1.0, 0.0, 1.0) : vec3(0.0, 1.0, 1.0), 0.5);
    return true;
}
bool FetchWarped(vec2 fc, out vec3 c)
{
    c = vec3(0.0);
    vec2 size = vec2(textureSize(src, 0));
    vec2 inv = 1.0 / size;
    if (RsWindow(fc, 0.0)) return false;                  // ReShade's window: as rendered
    if ((pc.flags & 65536u) != 0u && (pc.warpSrc & 16384u) != 0u)
    {
        // t49: the HUD capture's HUD as rendered, as in a moved flash below -- a see-through one is never the same in two frames, so only
        // the capture knows it (it was drawn from both frames, moved with the scene behind it)
        if (InOsd(fc) || GameFlowRaw(fc * inv).w < -0.5 || Still(ivec2(fc), size)) return false;
        return IpBoth(fc, size, c);
    }
    vec2 d = WarpShift(fc * inv) * size;
    if ((pc.flags & 8192u) != 0u) d = EdgeFade(fc, d, size);
    if (pc.warpSnapX > 0.0) d.x = round(d.x / pc.warpSnapX) * pc.warpSnapX;
    if (pc.warpSnapY > 0.0) d.y = round(d.y / pc.warpSnapY) * pc.warpSnapY;
    if (dot(d, d) < 0.0004) return false;
    if (InOsd(fc)) return false;                          // the BFI OSD: never moved (as DX 1.0.47)
    if (Still(ivec2(fc), size)) return false;
    vec2 p = fc - d;
    if ((pc.flags & 4096u) != 0u) p = EdgeMirror(p, size);
    if (InOsd(p)) return false;                           // and nothing moved is taken from it
    p = clamp(p, vec2(0.5), size - 0.5);
    if (MenuHere(fc, p, size)) return false;              // 1.0.80 (as DX): a menu
    // 1.0.60, the HUD capture (as DX's HUD mask): the game's motion marks its HUD (w = -1) -- a HUD pixel is never moved,
    // and no moved pixel is taken from the HUD
    if ((pc.warpSrc & 255u) != 0u && (GameFlow(fc * inv).w < -0.5 || GameFlow(p * inv).w < -0.5)) return false;
    if (Still(ivec2(p), size)) return false;
    gSrcPos = p;
    if (RsWindow(p, 2.0))                                 // the scene from under ReShade's window: from the frame without it
    {
        c = gFromPrev ? textureLod(prePrev, p * inv, 0.0).rgb : textureLod(preCur, p * inv, 0.0).rgb;
        return true;
    }
    // 1.0.64, FrameWarpWholePixels (as DX): each pixel taken whole, not blended from its neighbours
    const bool whole = (pc.flags & 2097152u) != 0u;
    const ivec2 pw = clamp(ivec2(floor(p)), ivec2(0), ivec2(size) - 1);
    if (gFromPrev)   // interpolation: from the frame before
    {
        c = whole ? texelFetch(srcPrev, pw, 0).rgb : textureLod(srcPrev, p * inv, 0.0).rgb;
        if ((pc.flags & 262144u) != 0u && (pc.flags & 131072u) != 0u && (gIpDbg == 2 || gIpDbg == 3)) c = mix(c, gIpDbg == 2 ? vec3(1.0, 0.0, 1.0) : vec3(1.0, 1.0, 0.0), 0.5);
        else if ((pc.flags & 262144u) != 0u && (pc.flags & 131072u) == 0u) c = mix(c, vec3(1.0, 0.0, 1.0), 0.5);   // 1.0.56: from the frame before
        return true;
    }
    if (whole) { c = texelFetch(srcLin, pw, 0).rgb; return true; }
    vec2 tc = floor(p - 0.5) + 0.5;
    vec2 f = p - tc;
    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    vec2 w3 = f * f * (-0.5 + 0.5 * f);
    vec2 w12 = w1 + w2;
    vec2 t0 = (tc - 1.0) * inv, t3 = (tc + 2.0) * inv, t12 = (tc + w2 / w12) * inv;
    c += textureLod(srcLin, vec2(t0.x,  t0.y),  0.0).rgb * (w0.x  * w0.y);
    c += textureLod(srcLin, vec2(t12.x, t0.y),  0.0).rgb * (w12.x * w0.y);
    c += textureLod(srcLin, vec2(t3.x,  t0.y),  0.0).rgb * (w3.x  * w0.y);
    c += textureLod(srcLin, vec2(t0.x,  t12.y), 0.0).rgb * (w0.x  * w12.y);
    c += textureLod(srcLin, vec2(t12.x, t12.y), 0.0).rgb * (w12.x * w12.y);
    c += textureLod(srcLin, vec2(t3.x,  t12.y), 0.0).rgb * (w3.x  * w12.y);
    c += textureLod(srcLin, vec2(t0.x,  t3.y),  0.0).rgb * (w0.x  * w3.y);
    c += textureLod(srcLin, vec2(t12.x, t3.y),  0.0).rgb * (w12.x * w3.y);
    c += textureLod(srcLin, vec2(t3.x,  t3.y),  0.0).rgb * (w3.x  * w3.y);
    if ((pc.flags & 262144u) != 0u && gIpDbg == 3) c = mix(c, vec3(1.0, 1.0, 0.0), 0.5);   // searched: yellow
    // 1.0.56, without splat: not found in the newer frame and not taken from the frame before (the background's motion)
    else if ((pc.flags & 262144u) != 0u && (pc.flags & 131072u) == 0u && gUncov) c = mix(c, vec3(0.0, 1.0, 1.0), 0.5);
    return true;
}
// 1.0.77 test, FrameWarpKeepShadows (warpSrc & 8192): a shadow or a reflection that stays with a car (or a character) on screen lies on ground whose
// motion is the road's, so moved flashes carried it off with the road and the rendered ones had it back: it flickered. The
// light around the pixel (x) and around the place it is taken from (p), from the map made once per pair of frames (shademap.comp):
// the step between them was there in the frame before too, and staying fits better than moving with the ground -- then the pixel gets
// the light of its own place, and only the ground's texture moves. (A mark on the ground between the two has moved past both by then.)
vec3 KeepShade(vec3 c, vec2 x, vec2 p)
{
    vec2 inv = 1.0 / vec2(textureSize(src, 0));
    vec4 a = textureLod(shadeMap, x * inv, 0.0), b = textureLod(shadeMap, p * inv, 0.0);   // each value times its weight (w)
    if (min(a.w, b.w) < 0.1) return c;
    a /= a.w; b /= b.w;
    float stp = abs(a.x - b.x), stay = a.y + b.y, moved = a.z + b.z;
    float k = smoothstep(0.45, 0.70, stp / (stp + stay + 0.01)) * smoothstep(0.02, 0.06, stp) * smoothstep(0.35, 0.60, moved / (moved + stay + 0.005));
    if (k <= 0.0) return c;
    float r = clamp(exp((a.x - b.x) * k), 0.2, 5.0);
    if (pc.outType == 2u) return LinToPq(PqToLin(c) * r);
    return c * r;
}
// 1.0.75 (FrameWarpZoom, as DX): the frame read between its pixels, Catmull-Rom as a moved flash is (9 bilinear taps)
vec3 SampleCR(vec2 p)
{
    vec2 inv = 1.0 / vec2(textureSize(srcLin, 0));
    vec2 tc = floor(p - 0.5) + 0.5;
    vec2 f = p - tc;
    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    vec2 w3 = f * f * (-0.5 + 0.5 * f);
    vec2 w12 = w1 + w2;
    vec2 t0 = (tc - 1.0) * inv, t3 = (tc + 2.0) * inv, t12 = (tc + w2 / w12) * inv;
    vec3 c = vec3(0.0);
    c += textureLod(srcLin, vec2(t0.x,  t0.y),  0.0).rgb * (w0.x  * w0.y);
    c += textureLod(srcLin, vec2(t12.x, t0.y),  0.0).rgb * (w12.x * w0.y);
    c += textureLod(srcLin, vec2(t3.x,  t0.y),  0.0).rgb * (w3.x  * w0.y);
    c += textureLod(srcLin, vec2(t0.x,  t12.y), 0.0).rgb * (w0.x  * w12.y);
    c += textureLod(srcLin, vec2(t12.x, t12.y), 0.0).rgb * (w12.x * w12.y);
    c += textureLod(srcLin, vec2(t3.x,  t12.y), 0.0).rgb * (w3.x  * w12.y);
    c += textureLod(srcLin, vec2(t0.x,  t3.y),  0.0).rgb * (w0.x  * w3.y);
    c += textureLod(srcLin, vec2(t12.x, t3.y),  0.0).rgb * (w12.x * w3.y);
    c += textureLod(srcLin, vec2(t3.x,  t3.y),  0.0).rgb * (w3.x  * w3.y);
    return c;
}
// The game's frame at output pixel fc (same size), moved ahead on a filled strobe cycle.
// 1.0.75 (FrameWarpZoom, as DX; warpSrc bits 16-23: tenths of a percent, no room left in the constants): zoomed in about
// the screen's centre on every flash, so a moved flash takes what a pan brings in from the hidden margin. The CRT
// hand-off's picture is zoomed already (its pass reads the frame through here).
vec3 Fetch(vec2 fc)
{
    if ((pc.flags & 524288u) != 0u) return texelFetch(crtFinal, ivec2(fc), 0).rgb;   // the CRT hand-off's picture
    float zoom = 1.0 + float((pc.warpSrc >> 16) & 255u) / 1000.0;
    if (zoom > 1.0001)
    {
        vec2 osz = vec2(textureSize(src, 0));
        fc = osz * 0.5 + (fc - osz * 0.5) / zoom;
    }
    if (pc.warp != 0.0)
    {
        vec3 m;
        if (FetchWarped(fc, m)) return (pc.warpSrc & 8192u) != 0u && (pc.flags & 262144u) == 0u ? KeepShade(m, fc, gSrcPos) : m;
    }
    gSrcPos = fc;
    if (zoom > 1.0001) return SampleCR(fc);
    return texelFetch(src, ivec2(fc), 0).rgb;
}
// FrameWarpHudLayerDebug (1.0.60 test, flags & 4194304): what the HUD capture holds still, tinted green
vec3 FetchT(vec2 fc)
{
    vec3 r = Fetch(fc);
    if ((pc.flags & 4194304u) != 0u && pc.warp != 0.0 && (pc.warpSrc & 255u) != 0u && GameFlow(fc / vec2(textureSize(src, 0))).w < -0.5)
        r = mix(r, vec3(0.0, 1.0, 0.0), 0.5);
    // FrameWarpVectorsDebug (1.0.75, warpSrc & 512; as DX): with FrameWarpMeasuredWhereWrong, orange where the measured motion
    // is used (as strongly), yellow where the game's motion and the measured motion disagree and the game's is kept
    if ((pc.warpSrc & 4096u) != 0u && gContact && pc.warp != 0.0) r = mix(r, vec3(1.0, 0.0, 1.0), 0.5);   // t26: magenta, kept in place
    if ((pc.warpSrc & 512u) != 0u && (pc.warpSrc & 1024u) != 0u && pc.warp != 0.0)
    {
        ivec2 fs = textureSize(fixTex, 0);
        vec4 m = texelFetch(fixTex, clamp(ivec2(fc / vec2(textureSize(src, 0)) * vec2(fs)), ivec2(0), fs - 1), 0);
        if (m.z > 0.05) r = mix(r, vec3(1.0, 0.5, 0.0), 0.6 * clamp(m.z, 0.0, 1.0));
        else if (m.w < -0.5) r = mix(r, vec3(1.0, 1.0, 0.0), 0.5);
    }
    return r;
}

// BFI highlight roll-off: hue-preserving shoulder toward the ceiling P.
vec3 Rolloff(vec3 lin, float g, float P, float k)
{
    float m = max(max(lin.r, lin.g), lin.b);
    vec3 r = lin * g;
    if (g > 1.0 && m > 1e-6)
    {
        float u = m / P;
        float v = g * u;
        k = clamp(k, 0.05, 0.99);
        if (u >= 1.0)
            r = lin;
        else if (v > k)
        {
            float a = (g - k) / (1.0 - k);
            float t = clamp((v - k) / (g - k), 0.0, 1.0);
            float o = k + (1.0 - k) * (1.0 - pow(1.0 - t, a));
            r = lin * (o / u);
        }
    }
    return r;
}

// Variable MPRT brightness budget: front-loaded fill, overflow wraps round.
float MprtScale(uint k, float litGain, float fl, float S)
{
    uint k0 = 0u;
    if (Inverted()) k0 = ((pc.flags & 2u) != 0u) ? (pc.frames / 2u) : 1u;
    uint pos = (k + pc.frames - k0) % pc.frames;
    float fill[8];
    float carry = 0.0;
    for (uint j = 0u; j < 8u; j++)
    {
        fill[j] = 0.0;
        if (j < pc.frames)
        {
            float want = Target((k0 + j) % pc.frames, litGain, fl) + carry;
            fill[j] = min(want, S);
            carry = want - fill[j];
        }
    }
    float s = 0.0;
    for (uint j2 = 0u; j2 < 8u; j2++)
    {
        if (j2 < pc.frames)
        {
            float add = min(carry, S - fill[j2]);
            carry -= add;
            if (j2 == pos) s = fill[j2] + add;
        }
    }
    return s;
}

// One pixel's light in sub-frame j of the cycle.
// LCD gradual saver (after the Blur Busters CRT simulator's slewing LCD Saver): see the DX add-on.
float Overlap(float a, float w, float j, float n)
{
    float o = max(0.0, min(a + w, j + 1.0) - max(a, j));
    o += max(0.0, min(a + w, j + 1.0 + n) - max(a, j + n));
    return o;
}
float GradualGain(uint j, float litGain, float fl, float S)
{
    float E = litGain - fl;
    if (E <= 0.0) return fl;
    float n = float(pc.frames);
    float h = min(E, max(S - fl, 1e-4));
    float w = E / h;
    if (w >= n) { w = n; h = E / n; }
    return fl + h * Overlap(pc.phase, w, float(j), n);
}

vec3 Strobe(vec3 lin, uint j, float litGain)
{
    if ((pc.flags & 16u) != 0u)
    {
        if (pc.method == 0u)
        {
            // Roll the highlights off once for the whole lit image, then share that light out.
            vec3 full = ((pc.flags & 1u) != 0u) ? Rolloff(lin, litGain, pc.ceilLin, pc.knee) : lin * litGain;
            vec3 base = lin * pc.dfloor;
            return base + (full - base) * Overlap(pc.phase, 1.0, float(j), float(pc.frames));
        }
        float mg = max(max(lin.r, lin.g), lin.b);
        float Sg = (mg > 1e-6) ? max(pc.ceilLin / mg, 1.0) : 1e6;
        return lin * GradualGain(j, litGain, pc.dfloor, Sg);
    }
    if (pc.method == 0u)
    {
        float g = Target(j, litGain, pc.dfloor);
        return ((pc.flags & 1u) != 0u) ? Rolloff(lin, g, pc.ceilLin, pc.knee) : lin * g;
    }
    float m = max(max(lin.r, lin.g), lin.b);
    float S = (m > 1e-6) ? max(pc.ceilLin / m, 1.0) : 1e6;
    return lin * MprtScale(j, litGain, pc.dfloor, S);
}

// Phosphor decay: share of a pixel's light that falls in sub-frame s when the
// beam excites it at phase phi (in sub-frames, 0..n) and it fades with time
// constant T (sub-frames). Periodic over the cycle: the shares add up to 1.
float DecayShare(uint s, float phi, float T, float n)
{
    float a = float(s) - phi;
    a = a - n * floor(a / n);
    float norm = 1.0 - exp(-n / T);
    float b = a + 1.0;
    if (b <= n) return (exp(-a / T) - exp(-b / T)) / norm;
    return (exp(-a / T) - exp(-n / T) + 1.0 - exp(-(b - n) / T)) / norm;
}

// The BFI picture for one pixel (fc: its centre, in pixels).
vec4 BfiShade(vec2 fc)
{
    vec3 c = FetchT(fc);
    if (pc.method == 2u) return vec4(pc.outType >= 4u ? Encode(Decode(c)) : c, 1.0);
    vec3 lin = Decode(c);
    float litGain = LitGain();
    vec3 o;
    if (pc.method == 3u)
    {
        // Hitch guard: every refresh at the strobe's average brightness, so
        // pausing and resuming BFI changes motion clarity only, not brightness.
        float a = 0.0;
        for (uint j = 0u; j < 8u; j++) if (j < pc.frames) a += Target(j, litGain, pc.dfloor);
        o = lin * (a / float(pc.frames));
    }
    else if ((pc.flags & 8u) != 0u && pc.decay > 0.0)
    {
        // Rolling scan with phosphor decay (Blur Busters CRT beam simulator
        // style): the beam sweeps the screen once per cycle, reaching row y at
        // phase y * frames; the row then fades, so its light spreads over the
        // following sub-frames. Each pixel still gets one full cycle's light,
        // and there is no seam: the band edge moves with the beam and fades.
        float n = float(pc.frames);
        float phi = (fc.y / float(textureSize(src, 0).y)) * n;
        float T = max(pc.decay, 0.02);
        o = vec3(0.0);
        for (uint j = 0u; j < 8u; j++)
        {
            if (j < pc.frames)
            {
                uint d = (pc.slot + pc.frames - j) % pc.frames;
                float e = DecayShare(d, phi, T, n);
                if (e > 1e-5) o += Strobe(lin, j, litGain) * e;
            }
        }
    }
    else if ((pc.flags & 8u) != 0u)
    {
        // Rolling scan: the screen is cut into one horizontal band per
        // sub-frame, and band b runs b sub-frames behind the top one, so the
        // lit band rolls down the screen and the screen as a whole never goes
        // dark. Each pixel still gets the same light over the cycle; across
        // the seam between two bands it is shared between their sub-frames.
        float H = float(textureSize(src, 0).y);
        float u = (fc.y / H) * float(pc.frames);
        uint band = min(uint(u), pc.frames - 1u);
        float f = u - float(band);
        float hw = max(pc.seam * float(pc.frames) * 0.5, 1e-4);
        o = Strobe(lin, (pc.slot + pc.frames - band) % pc.frames, litGain);
        float w = 0.0; uint nb = band;
        if (f < hw && band > 0u)                        { w = 0.5 * (1.0 - f / hw);         nb = band - 1u; }
        else if (1.0 - f < hw && band + 1u < pc.frames) { w = 0.5 * (1.0 - (1.0 - f) / hw); nb = band + 1u; }
        if (w > 0.0) o = mix(o, Strobe(lin, (pc.slot + pc.frames - nb) % pc.frames, litGain), w);
    }
    else o = Strobe(lin, pc.slot, litGain);
    if (pc.splitMode != 0u && pc.method < 2u)
    {
        // Split comparison (idea: unrefined803, #111): one side shows every refresh at the light the strobe gives over
        // its cycle -- the mean of what each refresh emits, after roll-off and the ceiling -- so both sides match in
        // brightness and differ only in motion clarity and flicker. It shows the newest game frame at every refresh, as a
        // display without BFI would (120 fps at 120 Hz: a new frame each refresh), while the BFI side keeps one frame per
        // strobe cycle.
        float t = pc.splitSeam > 0.0 ? smoothstep(pc.splitX - 0.5 * pc.splitSeam, pc.splitX + 0.5 * pc.splitSeam, fc.x)
                                     : step(pc.splitX, fc.x);
        float w = pc.splitMode == 1u ? 1.0 - t : t;
        if (w > 0.0)
        {
            vec3 a = vec3(0.0);
            vec3 linNew = Decode(texelFetch(srcNew, ivec2(fc.xy), 0).rgb);
            for (uint j = 0u; j < 8u; j++) if (j < pc.frames) a += Strobe(linNew, j, litGain);
            o = mix(o, a / float(pc.frames), w);
        }
    }
    if (pc.soften > 0.0 && pc.method < 2u)
    {
        // LCD phase swap: fade toward the steady average picture (the hitch guard's), which keeps the light
        // of every cycle the same while the strobe's depth goes down and back up.
        float a = 0.0;
        for (uint j = 0u; j < 8u; j++) if (j < pc.frames) a += Target(j, litGain, pc.dfloor);
        o = mix(o, lin * (a / float(pc.frames)), pc.soften);
    }
    return vec4(Encode(o), 1.0);
}
