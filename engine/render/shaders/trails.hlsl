// The streak behind an arrow (trails.h).

cbuffer TrailConstants : register(b0) {
    row_major float4x4 view_proj;
    float3 cam_pos;     float grey;
    float  near_plane;  float far_plane;   float pixel_angle;  float pad;
};

struct Seg { float3 a; float ka; float3 b; float kb; float width; float3 pad; };
Texture2D<float>       g_depth : register(t0);
StructuredBuffer<Seg>  g_segs  : register(t1);

struct Out {
    float4 clip : SV_Position;
    float  x    : TEXCOORD0;    // across, -1..1
    float  k    : TEXCOORD1;    // what is left of it here
};

Out vs_trail(uint vid : SV_VertexID) {
    const Seg s = g_segs[vid / 6u];
    const uint c = vid % 6u;
    const float x = (c == 0u || c == 2u || c == 5u) ? -1.0f : 1.0f;
    const bool  end = c == 2u || c == 4u || c == 5u;
    const float3 p = end ? s.b : s.a;
    const float  k = end ? s.kb : s.ka;
    const float3 to = p - cam_pos;
    // Looked at from behind, along its own way, there is no side to it: any will do.
    float3 side = cross(s.b - s.a, to);
    const float l = length(side);
    side = l > 1e-5f ? side / l : float3(1, 0, 0);
    const float w = max(s.width * (0.25f + 0.75f * k), length(to) * pixel_angle * 3.0f);
    Out o;
    o.clip = mul(float4(p + side * (x * 0.5f * w), 1.0f), view_proj);
    o.x = x;
    o.k = k;
    return o;
}

float4 ps_trail(Out i) : SV_Target0 {
    const float z = g_depth.Load(int3(int2(i.clip.xy), 0));
    if (z < 1.0f && near_plane * far_plane / (far_plane - z * (far_plane - near_plane)) < i.clip.w) discard;
    const float across = 1.0f - i.x * i.x;
    // By day it is up against a bright meadow; as bright beside a dark one it is neon.
    const float day = saturate(log2(max(grey, 1e-3f) / 0.3f) * 0.1f);
    const float a = lerp(0.45f, 0.9f, day) * across * i.k * i.k;
    return float4(float3(1.0f, 0.94f, 0.80f) * (lerp(1.6f, 8.0f, day) * grey * a), a);
}
