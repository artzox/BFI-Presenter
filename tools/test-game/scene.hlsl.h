// The test game's picture, drawn by a few pixel shaders: the scene, its motion vectors and depth, its HUD, and the finished frame.
static const char kHlsl[] = R"HLSL(
cbuffer C : register(b0)
{
    float4 cam, camP;          // camera now and at the frame before: x, height, z, turn
    float2 tm;                 // time now and at the frame before
    float2 size;               // of what is drawn
    float carZ, carZP;         // the car, now and before
    uint frameNo, flags;       // flags: 1 the HUD texture is laid over the frame, 2 the character's vectors leave out his own motion, 4 shadows
    uint scene;                // 1 the street, 2 the character (3 the same with flags 2), 4 the fence
    float runX, runXP;         // where the character is, now and at the frame before
};
Texture2D<float4> tScene : register(t0);
Texture2D<float4> tHud : register(t1);
float4 VS(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0, 0.0, 1.0); }

float Hash(float2 p) { p = frac(p * float2(0.1031, 0.1030)); p += dot(p, p.yx + 33.33); return frac((p.x + p.y) * p.x); }
float Noise(float2 p)
{
    float2 i = floor(p), f = p - i; f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(Hash(i), Hash(i + float2(1, 0)), f.x), lerp(Hash(i + float2(0, 1)), Hash(i + float2(1, 1)), f.x), f.y);
}
// ---- The character (scenes 2-4): runs left and right on the spot's meadow, 48 m of way there and back. Where he is, which way
// he faces (-1..1) and how his legs swing follow from the way run so far, s, so his place at any moment is exact.
float RunX(float s) { return s == carZ ? runX : runXP; }                // (worked out by the program)
float Facing(float s) { return clamp(cos(s * 0.1308997) * 4.0, -1.0, 1.0); }
static const int kLimbs = 12;
// limb i at way s: its two ends (across, up), how thick, how far in front (-) or behind (+) of his middle, its colour's number
void Limb(int i, float s, out float2 a, out float2 b, out float r, out float z, out int col)
{
    const float f = Facing(s), x = RunX(s), ph = s * 2.3, bob = 0.03 * cos(ph * 2.0);
    const float2 hip = float2(0.0, 0.90 + bob), neck = float2(0.06, 1.38 + bob);
    a = hip; b = neck; r = 0.155; z = 0.0; col = 0;                              // body
    if (i == 1) { a = float2(0.09, 1.62 + bob); b = a + float2(0.0, 0.03); r = 0.115; col = 1; }   // head
    if (i == 2) { a = float2(-0.02, 1.60 + bob); b = a + float2(-0.20 - 0.03 * sin(ph * 2.0), -0.16); r = 0.03; col = 2; z = 0.01; }   // hair
    if (i == 3) { a = float2(0.02, 1.50 + bob); b = float2(-0.38, 0.62 + bob); r = 0.014; col = 3; z = -0.17; }     // a thin blade on his back
    if (i >= 4)
    {
        const bool leg = i < 8; const float side = (i & 2) ? 1.0 : -1.0;          // the near and the far one, half a step apart
        const float w = sin(ph) * side * (leg ? 1.0 : -1.0), up = max(cos(ph) * side * (leg ? 1.0 : -1.0), 0.0);
        const float t0 = leg ? 0.62 * w + 0.12 : 0.7 * w, t1 = leg ? t0 - 0.25 - 1.0 * up : t0 + 1.0;
        const float l = leg ? 0.42 : 0.27;
        const float2 top = leg ? hip : neck - float2(0.02, 0.03), mid = top + l * float2(sin(t0), -cos(t0));
        a = (i & 1) ? mid : top; b = (i & 1) ? mid + l * float2(sin(t1), -cos(t1)) : mid;
        r = leg ? ((i & 1) ? 0.06 : 0.08) : 0.05; z = side * (leg ? 0.09 : 0.19); col = leg ? 4 : 5;
    }
    a = float2(x + f * a.x, max(a.y, r)); b = float2(x + f * b.x, max(b.y, r));   // feet stay on the ground
}
static const float kSpace = 8.0;                                       // a pillar and a walker every 8 m on each side
float WalkerX(float k, float side, float t) { return side * (3.4 + 0.6 * sin(t * 1.7 + k * 2.1 + side)); }
bool CarShape(float2 p)
{
    if (p.y < 0.0 || p.y > 1.4) return false;
    return p.y < 0.8 ? abs(p.x) < 0.93 : abs(p.x) < 0.93 - (p.y - 0.8) * 0.6;
}
bool WalkerShape(float2 p)
{
    if (dot(p - float2(0.0, 1.62), p - float2(0.0, 1.62)) < 0.0182) return true;
    if (abs(p.x) < 0.24 && p.y > 0.8 && p.y < 1.46) return true;
    return abs(abs(p.x) - 0.12) < 0.085 && p.y >= 0.0 && p.y <= 0.82;
}
struct Hit { float d; float3 p; int id; float k; float side; };       // id: 0 sky, 1 ground, 2 car, 3 pillar, 4 walker, 5 the character (k = limb), 6 wall, 7 tree, 8 fence
void Ray(float2 px, out float3 o, out float3 v)
{
    float2 n = float2(px.x / size.x * 2.0 - 1.0, 1.0 - px.y / size.y * 2.0);
    float x = n.x, y = n.y * size.y / size.x, s = sin(cam.w), c = cos(cam.w);
    o = cam.xyz; v = float3(x * c + s, y, c - x * s);
}
bool TreeShape(float2 p, float k)
{
    if (p.y < 0.0) return false;
    if (p.y < 2.2 && abs(p.x) < 0.16) return true;
    float2 c = p - float2(0.0, 3.0); c.y *= 0.85;
    return length(c) < 1.15 + 0.5 * (Noise(p * 5.0 + k * 7.0) - 0.5) + 0.25 * (Noise(p * 17.0 + k) - 0.5);
}
bool FenceShape(float2 p)
{
    if (p.y < 0.0 || p.y > 1.5) return false;
    return abs(p.x - floor(p.x / 0.22) * 0.22 - 0.11) < 0.012 || abs(p.y - 1.42) < 0.025 || abs(p.y - 0.25) < 0.02;
}
void TraceMeadow(float3 o, float3 v, inout Hit h)
{
    float d; float3 p;
    if (abs(v.z) < 1e-4) return;
    d = (11.0 - o.z) / v.z; p = o + v * d;
    if (d > 0.1 && d < h.d && p.y >= 0.0 && p.y < 3.6 + (frac(p.x / 1.6) < 0.5 ? 0.45 : 0.0)) { h.d = d; h.p = p; h.id = 6; }
    [loop] for (int j = 0; j < 2; j++)                                    // two rows of trees behind him
    {
        d = ((j ? 7.5 : 3.6) - o.z) / v.z; p = o + v * d;
        float sp = j ? 4.0 : 6.5, k = floor(p.x / sp); float2 q = float2(p.x - (k + 0.5) * sp, p.y);
        if (d > 0.1 && d < h.d && TreeShape(q, k + j * 31.0)) { h.d = d; h.p = p; h.id = 7; h.k = k; }
    }
    if (scene == 4u) { d = (-1.6 - o.z) / v.z; p = o + v * d; if (d > 0.1 && d < h.d && FenceShape(p.xy)) { h.d = d; h.p = p; h.id = 8; } }
    d = -o.z / v.z; p = o + v * d;
    if (d > 0.1 && abs(p.x - RunX(carZ)) < 1.3 && p.y < 2.0)               // near him: his limbs, each in a plane of its own
        [loop] for (int i = 0; i < kLimbs; i++)
        {
            float2 a, b; float r, z; int col; Limb(i, carZ, a, b, r, z, col);
            d = (z - o.z) / v.z; p = o + v * d;
            float2 ab = b - a, ap = p.xy - a; float t = saturate(dot(ap, ab) / max(dot(ab, ab), 1e-6));
            if (d > 0.1 && d < h.d && length(ap - ab * t) < r) { h.d = d; h.p = p; h.id = 5; h.k = i; }
        }
}
Hit Trace(float2 px)
{
    float3 o, v; Ray(px, o, v);
    Hit h; h.d = 1e9; h.p = float3(0, 0, 0); h.id = 0; h.k = 0; h.side = 0;
    if (v.y < -1e-5) { float d = -o.y / v.y; if (d < 400.0) { h.d = d; h.p = o + v * d; h.id = 1; } }
    if (scene >= 2u) { TraceMeadow(o, v, h); return h; }
    if (abs(v.z) > 1e-4)
    {
        float d = (carZ - o.z) / v.z; float3 p = o + v * d;
        if (d > 0.1 && d < h.d && CarShape(p.xy)) { h.d = d; h.p = p; h.id = 2; }
        float k0 = floor(o.z / kSpace);
        [loop] for (int i = -12; i <= 12; i++)
        {
            float k = k0 + i; d = (k * kSpace - o.z) / v.z;
            if (d > 0.1 && d < h.d)
            {
                p = o + v * d;
                if (abs(abs(p.x) - 5.0) < 0.22 && p.y >= 0.0 && p.y < 3.4) { h.d = d; h.p = p; h.id = 3; h.k = k; }
            }
            d = (k * kSpace + 4.0 - o.z) / v.z;
            if (d > 0.1 && d < h.d)
            {
                p = o + v * d; float side = p.x < 0.0 ? -1.0 : 1.0;
                if (WalkerShape(float2(p.x - WalkerX(k, side, tm.x), p.y))) { h.d = d; h.p = p; h.id = 4; h.k = k; h.side = side; }
            }
        }
    }
    return h;
}
// How much light a place on the ground gets: the car and the character take their shadow with them, and as in a game the vectors
// know nothing of it (they are the ground's).
float Shade(float3 p)
{
    if (!(flags & 4u)) return 1.0;
    if (scene >= 2u) { float2 q = float2((p.x - RunX(carZ)) / 0.55, p.z / 0.32); return 1.0 - 0.6 * (1.0 - smoothstep(0.35, 1.0, length(q))); }
    float2 q = smoothstep(-0.28, 0.28, float2(1.0 - abs(p.x), min(p.z - carZ + 1.0, 4.5 - (p.z - carZ))));
    return 1.0 - 0.65 * q.x * q.y;
}
float3 PaintLit(Hit h, float2 px)
{
    float3 p = h.p;
    if (h.id == 0) return lerp(float3(0.62, 0.72, 0.85), float3(0.30, 0.45, 0.72), saturate(1.0 - 2.0 * px.y / size.y));
    if (scene >= 2u && h.id == 1)                                          // meadow, a path where he runs
    {
        float n = saturate(18.0 / h.d) * (0.55 * (Noise(p.xz * 11.0) - 0.5) + 0.35 * (Noise(p.xz * 2.5) - 0.5));
        return abs(p.z) < 0.7 + 0.2 * Noise(p.xz) ? float3(0.46, 0.38, 0.27) * (1.0 + n) : float3(0.22, 0.38, 0.13) * (1.0 + 1.3 * n);
    }
    if (h.id == 5)
    {
        float2 a, b; float r, z; int col; Limb((int)h.k, carZ, a, b, r, z, col);
        float2 ab = normalize(b - a + float2(0.0, 1e-5)), q = p.xy - a; float u = dot(q, ab), w = dot(q, float2(ab.y, -ab.x)) / r;
        static const float3 c[6] = { float3(0.55, 0.16, 0.13), float3(0.82, 0.62, 0.50), float3(0.16, 0.10, 0.07), float3(0.80, 0.82, 0.86), float3(0.17, 0.16, 0.20), float3(0.62, 0.22, 0.16) };
        return c[col] * (1.0 - 0.45 * w * w) * (col == 0 || col == 5 ? 0.8 + 0.4 * step(0.5, frac(u * 9.0)) : 1.0);
    }
    if (h.id == 6)
    {
        float2 q = float2(p.x / 0.7, p.y / 0.35); float row = floor(q.y); q.x += 0.5 * (row - 2.0 * floor(row * 0.5));
        float2 f = frac(q); if (f.x < 0.04 || f.y < 0.08) return float3(0.33, 0.32, 0.31);
        return float3(0.55, 0.53, 0.49) * (0.75 + 0.35 * Hash(floor(q) + 3.0) + 0.25 * (Noise(p.xy * 9.0) - 0.5));
    }
    if (h.id == 7)
    {
        if (p.y < 1.75) return float3(0.27, 0.19, 0.12) * (0.7 + 0.6 * Noise(float2(p.x * 22.0, p.y * 4.0)));
        return float3(0.13, 0.30, 0.09) * (0.45 + 1.4 * Noise(p.xy * 7.0) * Noise(p.xy * 19.0 + 5.0) + 0.5 * Noise(p.xy * 3.0));
    }
    if (h.id == 8) return float3(0.10, 0.10, 0.11);
    if (h.id == 1)
    {
        float a = 0.30 + saturate(14.0 / h.d) * (0.22 * (Noise(p.xz * 14.0) - 0.5) + 0.14 * (Noise(p.xz * 3.0) - 0.5));
        if (abs(p.x) > 2.6) return float3(a * 0.75, a * 1.15, a * 0.6);
        float z = p.z - floor(p.z / 4.0) * 4.0;
        if (abs(abs(p.x) - 1.9) < 0.07 && z < 2.2) a = 0.85;
        return float3(a, a, a * 1.05);
    }
    if (h.id == 2)
    {
        float3 c = float3(0.70, 0.08, 0.06);
        if (p.y > 0.85) c = float3(0.07, 0.09, 0.13);
        if (p.y < 0.28) c = float3(0.05, 0.05, 0.055);
        if (abs(abs(p.x) - 0.72) < 0.13 && abs(p.y - 0.58) < 0.06) c = float3(1.0, 0.45, 0.35);
        if (abs(abs(p.x) - 0.5) < 0.09 && abs(p.y - 0.2) < 0.045) c = float3(0.75, 0.75, 0.78);
        if (abs(p.x) < 0.26 && abs(p.y - 0.45) < 0.07) c = float3(0.93, 0.90, 0.70);
        return c;
    }
    if (h.id == 3) { float r = p.y - floor(p.y / 0.4) * 0.4; return r < 0.04 ? float3(0.55, 0.53, 0.5) : float3(0.50, 0.26, 0.19) * (0.8 + 0.4 * Noise(p.xy * 20.0)); }
    float x = p.x - WalkerX(h.k, h.side, tm.x);
    if (p.y > 1.42) return float3(0.80, 0.60, 0.48);
    if (p.y < 0.85) return float3(0.16, 0.14, 0.13);
    float s = x * 14.0 + p.y * 9.0; return (0.8 + 0.3 * (s - floor(s))) * (h.side < 0.0 ? float3(0.20, 0.32, 0.62) : float3(0.62, 0.50, 0.16));
}
float3 Paint(Hit h, float2 px) { float3 c = PaintLit(h, px); return h.id == 1 ? c * Shade(h.p) : c; }
float4 PSScene(float4 pos : SV_Position) : SV_Target
{
    float3 c = float3(0, 0, 0);
    [loop] for (int i = 0; i < 4; i++) { float2 px = pos.xy + float2((i & 1) ? 0.25 : -0.25, (i & 2) ? 0.25 : -0.25); c += Paint(Trace(px), px); }
    return float4(c * 0.25, 1.0);
}
struct Motion { float2 mv : SV_Target0; float depth : SV_Target1; };
// As a game gives them to DLSS: from this pixel to where the same point was at the frame before, in pixels of this size; depth
// reversed (near = 1).
Motion PSMotion(float4 pos : SV_Position)
{
    Motion m; m.mv = float2(0, 0); m.depth = 0.0;
    Hit h = Trace(pos.xy);
    float3 q;
    if (h.id == 0) { float3 o, v; Ray(pos.xy, o, v); q = camP.xyz + v * 1e5; }   // the sky moves only when the camera turns
    else
    {
        q = h.p; m.depth = saturate(0.1 / h.d);
        if (h.id == 2) q.z += carZP - carZ;
        if (h.id == 5 && !(flags & 2u))                                   // where this point of the limb was at the frame before
        {
            float2 a, b, a1, b1; float r, z; int col; Limb((int)h.k, carZ, a, b, r, z, col); Limb((int)h.k, carZP, a1, b1, r, z, col);
            float2 ab = b - a, ab1 = b1 - a1, w = q.xy - a; float n = max(dot(ab, ab), 1e-6);
            float u = dot(w, ab) / n, len = sqrt(n), s = dot(w, float2(ab.y, -ab.x)) / len, len1 = max(length(ab1), 1e-3);
            q.xy = a1 + ab1 * u + float2(ab1.y, -ab1.x) / len1 * s;
        }
        if (h.id == 4) q.x += WalkerX(h.k, h.side, tm.y) - WalkerX(h.k, h.side, tm.x);
    }
    q -= camP.xyz;
    float s = sin(camP.w), c = cos(camP.w);
    float x = q.x * c - q.z * s, z = q.x * s + q.z * c;
    if (z > 0.02)
    {
        float2 n = float2(x / z, q.y / z * size.x / size.y);
        m.mv = float2((n.x + 1.0) * 0.5 * size.x, (1.0 - n.y) * 0.5 * size.y) - pos.xy;
    }
    return m;
}
// The frame: the upscaled scene as it is, or with the HUD texture laid over it (flags 1).
float4 PSFrame(float4 pos : SV_Position) : SV_Target
{
    float3 c = tScene.Load(int3(pos.xy, 0)).rgb;
    if (flags & 1u) { float4 h = tHud.Load(int3(pos.xy, 0)); c = h.rgb + (1.0 - h.a) * c; }
    return float4(c, 1.0);
}
// The HUD's parts, one rectangle a draw: colour already multiplied by its cover, blended over what is there.
cbuffer R : register(b1) { float4 rect, colour; };                     // in pixels: left, top, right, bottom
float4 VSHud(uint id : SV_VertexID) : SV_Position
{
    float2 p = float2((id & 1) ? rect.z : rect.x, (id & 2) ? rect.w : rect.y) / size;
    return float4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);
}
float4 PSHud(float4 pos : SV_Position) : SV_Target { return float4(colour.rgb * colour.a, colour.a); }
float4 PSHelp(float4 pos : SV_Position) : SV_Target { return float4(tScene.Load(int3(pos.xy - rect.xy, 0)).rgb * colour.a, colour.a); }   // the options window
// The load: work with no picture (a small target nobody sees). colour.x: times round, each a few sines.
float4 PSLoad(float4 pos : SV_Position) : SV_Target
{
    float a = pos.x * 0.013, b = pos.y * 0.017; const uint n = (uint)colour.x;
    [loop] for (uint i = 0; i < n; i++) { a = sin(a * 1.7 + b); b = cos(b * 1.3 + a); }
    return float4(a, b, 0, 1);
}
)HLSL";
