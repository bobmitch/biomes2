// ---------------------------------------------------------------------------
// THE FAR WAKES' TEXTURE (ADR-026 phase 5, far_wakes.h): every hull's
// closed-form Kelvin wake (far_wake.h) worked out ONCE per texel of a 512 m
// window round the camera, 1 m texels, where the sea used to work it out per
// pixel -- along a track of 64 crumbs, for every pixel and every vertex, 2.3
// ms at 4K. Where the solver's own window covers the sea, nothing: the two
// hand over across the window's faded edge, as wake_fade has it.
// ---------------------------------------------------------------------------
cbuffer FarConstants : register(b0) {
    float4 g_win;     // corner x, z; texel m; texels a side
    float4 g_cover;   // the solver's window: middle x, z, 1 / extent (0: none)
};
StructuredBuffer<float4> g_far_wake : register(t0);
RWTexture2D<float4> u_out : register(u0);

#include "engine/render/far_wake.h"

[numthreads(8, 8, 1)]
void cs_far(uint3 id : SV_DispatchThreadID) {
    const float2 p = g_win.xy + (float2(id.xy) + 0.5f) * g_win.z;
    float cover = 1.0f;
    if (g_cover.z > 0.0f) {
        const float2 d = abs(p - g_cover.xy);
        cover = 1.0f - saturate((0.5f / g_cover.z - 10.0f - max(d.x, d.y)) / 6.0f);
    }
    float4 o = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (cover > 0.0f) {
        float dx, dz, sl;
        const float h = fw_far(p.x, p.y, dx, dz, sl);
        o = float4(h, dx, dz, sl) * cover;
    }
    u_out[id.xy] = o;
}
