// The test game's picture, drawn by three pixel shaders: the scene, its motion vectors and depth, and the frame with its HUD.
static const char kHlsl[] = R"HLSL(
cbuffer C : register(b0)
{
    float4 cam, camP;          // camera now and at the frame before: x, height, z, turn
    float2 tm;                 // time now and at the frame before
    float2 size;               // of what is drawn
    float carZ, carZP;         // the car, now and before
    uint frameNo, flags;       // flags: 1 HUD, 2 the stand-in is in use
};
Texture2D<float4> tScene : register(t0);
float4 VS(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0, 0.0, 1.0); }

float Hash(float2 p) { p = frac(p * float2(0.1031, 0.1030)); p += dot(p, p.yx + 33.33); return frac((p.x + p.y) * p.x); }
float Noise(float2 p)
{
    float2 i = floor(p), f = p - i; f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(Hash(i), Hash(i + float2(1, 0)), f.x), lerp(Hash(i + float2(0, 1)), Hash(i + float2(1, 1)), f.x), f.y);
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
struct Hit { float d; float3 p; int id; float k; float side; };       // id: 0 sky, 1 ground, 2 car, 3 pillar, 4 walker
void Ray(float2 px, out float3 o, out float3 v)
{
    float2 n = float2(px.x / size.x * 2.0 - 1.0, 1.0 - px.y / size.y * 2.0);
    float x = n.x, y = n.y * size.y / size.x, s = sin(cam.w), c = cos(cam.w);
    o = cam.xyz; v = float3(x * c + s, y, c - x * s);
}
Hit Trace(float2 px)
{
    float3 o, v; Ray(px, o, v);
    Hit h; h.d = 1e9; h.p = float3(0, 0, 0); h.id = 0; h.k = 0; h.side = 0;
    if (v.y < -1e-5) { float d = -o.y / v.y; if (d < 400.0) { h.d = d; h.p = o + v * d; h.id = 1; } }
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
float3 Paint(Hit h, float2 px)
{
    float3 p = h.p;
    if (h.id == 0) return lerp(float3(0.62, 0.72, 0.85), float3(0.30, 0.45, 0.72), saturate(1.0 - 2.0 * px.y / size.y));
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
bool In(float2 p, float x, float y, float w, float h) { return p.x >= x && p.y >= y && p.x < x + w && p.y < y + h; }
float4 PSFrame(float4 pos : SV_Position) : SV_Target
{
    float3 c = tScene.Load(int3(pos.xy, 0)).rgb;
    if (!(flags & 1u)) return float4(c, 1.0);
    float u = size.y / 720.0; float2 p = pos.xy / u; float W = size.x / u;   // the HUD, laid out for 720 lines
    if (In(p, W - 300, 40, 250, 110)) c = lerp(c, float3(0.02, 0.05, 0.10), 0.45);                                       // see-through panel
    if (In(p, W - 286, 56, 90, 6) || In(p, W - 286, 72, 200, 3) || In(p, W - 286, 82, 170, 3)) c = float3(1, 1, 1);
    if (In(p, 50, 610, 300, 60)) c = float3(0.05, 0.06, 0.08);                                                            // solid panel
    [loop] for (int b = 0; b < 10; b++) if (In(p, 64 + b * 27, 626, 20, 28)) c = ((frameNo >> b) & 1u) ? float3(0.95, 0.93, 0.85) : float3(0.2, 0.2, 0.22);   // frame number
    if (In(p, 50, 40, 240, 12)) c = p.x < 50 + 170 ? float3(0.75, 0.12, 0.10) : float3(0.15, 0.05, 0.05);
    float2 m = abs(p - float2(W * 0.5, 360)); if ((m.x < 0.8 && m.y < 14) || (m.y < 0.8 && m.x < 14)) c = float3(1, 1, 1);  // crosshair
    if (In(p, 310, 40, 12, 12)) c = (flags & 2u) ? float3(0.1, 0.85, 0.2) : float3(0.95, 0.1, 0.1);                       // the stand-in: green in use, red not
    return float4(c, 1.0);
}
)HLSL";
