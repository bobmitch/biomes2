// ---------------------------------------------------------------------------
// Strand hair: the layers laid over the lit scene (docs/adr-029 decision 7).
//
// The resolve covers the groom's rectangle, one triangle pair. A pixel's front
// fragments are found again from their segments' names (hair_cover.hlsli), laid
// over each other, and what they do not account for of the pixel's whole coverage
// takes the deepest's light. Twice: ps_hair blends the colour and tests depth;
// ps_hair_depth then writes depth and motion where the hair is most of the pixel.
// ---------------------------------------------------------------------------
#include "engine/render/shaders/shadow.hlsli"
#include "engine/render/shaders/motion.hlsli"
#include "engine/render/shaders/hair_common.hlsli"
#include "engine/render/shaders/hair_cover.hlsli"

// The air between, exactly as cs_composite lays it: it has already run.
#include "engine/render/shaders/post_constants.hlsli"
Texture2D<float4> g_skyview     : register(t7);
Texture3D<float4> g_ap          : register(t8);
Texture3D<float4> g_fog         : register(t9);
Texture3D<float>  g_fog_open    : register(t16);
Texture3D<float2> g_haze_shadow : register(t17);
Texture2D<float>  g_cloud_shadow : register(t14);
SamplerState g_linear : register(s0);
SamplerState g_wrap_u : register(s2);
#include "engine/render/atmosphere.h"
#include "engine/render/lighting_units.h"
#define HAZE_TERRAIN_SHADOW
#include "engine/render/shaders/haze.hlsli"
#include "engine/render/shaders/cloud_shadow.hlsli"

StructuredBuffer<float4> d_pos   : register(t0, space1);
StructuredBuffer<float4> d_prev  : register(t1, space1);
StructuredBuffer<uint>   d_vis   : register(t2, space1);
StructuredBuffer<uint2>  d_shade : register(t3, space1);
cbuffer HairPass : register(b1, space1) {
    float d_side;      // 0 all of it; 1 only what is under the water, 2 only what is over it
};

float4 vs_hair(uint id : SV_VertexID) : SV_Position {
    const float2 c = float2(id & 1u, id >> 1u);
    const float2 px = (float2(h_rect.xy) + c * float2(h_rect.zw)) * h_screen.z;
    return float4(px / h_screen.xy * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
}

float3 shade_of(uint i) {
    const uint2 v = d_shade[i];
    return float3(f16tof32(v.x), f16tof32(v.x >> 16), f16tof32(v.y));
}

struct HairPixel { float4 c; float z; float2 motion; };

HairPixel resolve(float4 at) {
    HairPixel o;
    o.c = 0.0f;
    o.z = 1.0f;
    o.motion = 0.0f;
    const int2 px = int2(at.xy / h_screen.z) - h_rect.xy;
    if (any(px < 0) || any(px >= h_rect.zw)) return o;
    const uint b = h_n2.y + (uint(px.y) * uint(h_rect.z) + uint(px.x)) * HAIR_WORDS;
    const uint sum = d_vis[b + HAIR_LAYERS];
    if (sum == 0u) return o;
    // Strands at random leave Poisson's gaps.
    const float total = 1.0f - exp(-float(sum) * (1.0f / 4096.0f));
    float left = 1.0f, wsum = 0.0f, wd = 0.0f;
    float3 front = 0.0f, rest = 0.0f;
    bool first = true;
    [loop] for (uint k = 0u; k < HAIR_LAYERS; ++k) {
        const uint v = d_vis[b + k];
        if (v == 0xFFFFFFFFu) break;
        const uint pa = v & 0x3FFFFFu, pb = pa + h_n.w;
        HairSeg q;
        if (!hair_seg(d_pos[pa], d_pos[pb], q)) continue;
        float t;
        const float cov = min(hair_cover(q, px, t), 1.0f);
        const float w = hair_depth(q, t);
        const float ts = t * w / q.wb;     // along the segment itself
        const float3 c = lerp(shade_of(pa), shade_of(pb), saturate(ts));
        front += left * cov * c;
        left *= 1.0f - cov;
        const float r = max(cov, 0.01f) * pow(4.0f, float(k));
        rest += r * c;
        wsum += r;
        if (first) {
            first = false;
            o.z = hair_ndc_z(w);
            const float3 now = lerp(d_pos[pa].xyz, d_pos[pb].xyz, saturate(ts));
            if (d_side > 0.5f) {
                const bool under = h_water.y > 0.5f && now.y < h_water.x;
                if (under != (d_side < 1.5f)) return (HairPixel)0;
            }
            // Where this point of this strand WAS; one not drawn last frame has
            // only the head's own motion.
            const bool had = h_org_prev.w > 0.5f && pa / h_n.y < h_n2.x;
            const float3 was = had ? lerp(d_prev[pa].xyz, d_prev[pb].xyz, saturate(ts)) : now;
            o.motion = motion_uv(motion_clip_now(now + h_org_cam.xyz), motion_clip_prev(was + h_org_prev.xyz));
        }
    }
    if (wsum <= 0.0f) return o;
    const float seen = 1.0f - left;
    o.c = float4(front + max(total - seen, 0.0f) * rest / wsum, max(total, seen)) * h_dial.w;
    if (h_dial.z > 1.5f && h_dial.z < 2.5f) o.c = float4(total.xxx * 3000.0f, 1.0f);
    return o;
}

float linear_z(float z) { return near_plane * far_plane / (far_plane - z * (far_plane - near_plane)); }

// post.hlsl's cs_composite, over a premultiplied colour; not the near clouds.
float4 air_over(float4 c, float2 uv, float3 rel, float vz) {
    const float dist = length(rel);
    if (water_ext.w > 0.5f) {
        // The eye is under water, and this is drawn after cs_underwater: its own
        // arithmetic, for the water between. Drawn before it, a wisp gave its
        // depth to all that showed through it, and the seabed ten metres behind
        // was seen through one metre of water: a dry, bright fringe.
        const float3 d = rel / max(dist, 1e-3f), ext = water_ext.rgb;
        const float cls = clouds_on > 0.5f ? cloud_shadow_at(g_cloud_shadow, g_linear, cloud_shadow, sun_dir, cam_pos) : 1.0f;
        const float3 S = (water_sun.rgb * cls + water_sky.rgb) * exp(-ext * max(water_sun.w - cam_pos.y, 0.0f));
        const float up = 1.0f - d.y;
        const float3 glow = S * (up > 1e-4f ? (1.0f - exp(-ext * up * dist)) / up : ext * dist);
        c.rgb = c.rgb * exp(-ext * (dist + clamp(water_sun.w - cam_pos.y - rel.y, 0.0f, 1e4f))) + glow * c.a;
        return c;
    }
    const float4 ap = aerial(uv, dist);
    float lit = lerp(cam_sky, 1.0f, saturate((dist - 64.0f) / 192.0f));
    if (fog_on > 0.5f) {
        const float w = log(max(vz, fog_near) / fog_near) / fog_log_ratio * 128.0f;
        lit *= g_fog_open.SampleLevel(g_linear, float3(uv, saturate((w - 0.5f) / 128.0f)), 0);
        if (storm.y > 0.999f) lit = min(lit, cam_sky);
    } else {
        lit = lerp(lit, cam_sky, saturate(storm.y));
    }
    c.rgb = c.rgb * ap.a + ap.rgb * (lit * storm.x * c.a);
    const float4 hf = height_fog_shadowed(cam_pos, rel / max(dist, 1e-3f), dist, lit, uv);
    c.rgb = c.rgb * hf.a + hf.rgb * c.a;
    const float4 mf = mist(uv, vz);
    c.rgb = c.rgb * mf.a + mf.rgb * c.a;
    return c;
}

struct HairOut { float4 c : SV_Target0; float z : SV_Depth; };
HairOut ps_hair(float4 at : SV_Position) {
    const HairPixel p = resolve(at);
    if (p.c.a <= 0.002f) discard;
    HairOut o;
    const float2 uv = at.xy * inv_size;
    const float vz = linear_z(p.z);
    const float4 h = mul(float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, p.z, 1.0f), inv_view_proj);
    o.c = air_over(p.c, uv, h.xyz / h.w, vz);
    o.z = p.z;
    return o;
}

struct HairDepthOut { float2 motion : SV_Target0; float z : SV_Depth; };
HairDepthOut ps_hair_depth(float4 at : SV_Position) {
    const HairPixel p = resolve(at);
    // Under a surface still to be drawn, the water is laid by this depth: only
    // where hair is most of what is seen.
    if (p.c.a < (d_side > 0.5f && d_side < 1.5f ? 0.75f : 0.35f)) discard;
    HairDepthOut o;
    o.motion = p.motion;
    o.z = p.z;
    return o;
}
