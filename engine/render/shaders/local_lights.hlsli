// ---------------------------------------------------------------------------
// Shading by local lights (ADR-004 L3): a pixel walks the lights of its
// froxel cluster (lights.hlsl) and adds each one's light through the same
// BRDF the sun uses (lighting.hlsli), shadowed by the light atlas where the
// light has a shadow.
//
// Include after shadow.hlsli (the cluster parameters and the camera ride in
// ShadowConstants) and lighting.hlsli. The buffers sit at fixed slots of the
// renderer's shader-visible heap, reached through a second range of the
// table every lit pipeline already binds for the sun's shadow map: no root
// parameter changed.
//
// The light goes into the AMBIENT target, so GTAO darkens it in creases. For
// a point light that is not quite right -- AO is meant for light from the
// whole sky -- and it is the cheapest honest place for it until the post
// chain has a third target to keep it in.
// ---------------------------------------------------------------------------
#ifndef ENGINE_LOCAL_LIGHTS_HLSLI
#define ENGINE_LOCAL_LIGHTS_HLSLI

struct LocalLightGpu {
    float3 pos;      float range;
    float3 intensity; float type;      // candela per channel; 0 point, 1 spot
    float3 spot_dir; float cos_outer;
    float  cos_inner; int shadow;      // first face in g_light_faces, or -1
    float  moving;    float flame;     // 1: moved within 60 frames; 1: a flame (local_lights.h)
};

struct LightFaceGpu {
    row_major float4x4 view_proj;
    float4 rect;                       // atlas uv: x, y, size, one texel
};

StructuredBuffer<LocalLightGpu> g_lights      : register(t20);
StructuredBuffer<uint>          g_cluster_n   : register(t21);
StructuredBuffer<uint>          g_cluster_ix  : register(t22);
Texture2D<float>                g_light_atlas : register(t23);
StructuredBuffer<LightFaceGpu>  g_light_faces : register(t24);

static const uint kClusterMaxItems = 128;  // local_lights.h, lights.hlsl

uint cluster_of(float3 world, float4 clip) {
    const uint nx = uint(l_cluster.x), ny = uint(l_cluster.y), nz = uint(l_cluster.z);
    const uint tx = min(uint(clip.x * l_cluster.x / l_cluster2.z), nx - 1u);
    const uint ty = min(uint(clip.y * l_cluster.y / l_cluster2.w), ny - 1u);
    const float z = max(dot(world - shadow_cam, l_cam_fwd.xyz), l_cluster2.x);
    const uint tz = min(uint(log(z / l_cluster2.x) * l_cluster2.y), nz - 1u);
    return (tz * ny + ty) * nx + tx;
}

// Illuminance (lux) the light puts on a surface facing it, and the unit
// vector towards it. Inverse square, windowed to zero at the range
// (Karis/Frostbite: (1 - (d/r)^4)^2), never closer than 10 cm.
float3 light_illuminance(LocalLightGpu L, float3 world, out float3 l) {
    const float3 v = L.pos - world;
    const float d2 = max(dot(v, v), 1e-6f);
    l = v * rsqrt(d2);
    const float x = d2 / (L.range * L.range);
    const float w = saturate(1.0f - x * x);
    float3 E = L.intensity * (w * w / max(d2, 0.01f));
    if (L.type > 0.5f) E *= smoothstep(L.cos_outer, L.cos_inner, dot(-l, L.spot_dir));
    return E;
}

// The light's visibility at `world`, from its cube (or, for a spot, its one
// face) in the atlas. 2x2 PCF through the comparison sampler, clamped
// inside the tile so a neighbour's depths never bleed in.
float local_shadow_taps(LocalLightGpu L, float3 world, float3 n, float3 l, bool one_tap) {
    if (L.shadow < 0) return 1.0f;
    const float3 d = world - L.pos;
    const float3 a = abs(d);
    uint face = 0u;
    if (L.type < 0.5f) {
        if (a.x >= a.y && a.x >= a.z) face = d.x > 0.0f ? 0u : 1u;
        else if (a.y >= a.z)          face = d.y > 0.0f ? 2u : 3u;
        else                          face = d.z > 0.0f ? 4u : 5u;
    }
    const LightFaceGpu f = g_light_faces[uint(L.shadow) + face];
    // A texel's world size at this distance (a ~95 degree face over the
    // tile's own resolution), for a normal offset of a texel and a half and
    // a push towards the light: what stops a surface shadowing itself.
    //
    // THE RESOLUTION IS READ FROM THE RECT, not written as 512: the tile
    // size follows the light now (ADR-010 decision 8b), and `rect.z` is the
    // tile across the atlas while `rect.w` is one atlas texel, so their
    // ratio is the tile's own side in texels. Left at 512 a 256 tile would
    // self-shadow, because the bias would be half the texel it needs.
    const float res = f.rect.z / f.rect.w;
    const float texel = 2.2f * length(d) / res;
    const float3 p = world + n * (1.5f * texel) + l * (0.02f + texel);
    const float4 c = mul(float4(p, 1.0f), f.view_proj);
    if (c.w <= 0.0f) return 1.0f;
    const float3 ndc = c.xyz / c.w;
    const float2 tuv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
    const float m = 1.5f / res;
    const float2 uv = f.rect.xy + clamp(tuv, m, 1.0f - m) * f.rect.z;
    const float t = f.rect.w;
    if (one_tap) return g_light_atlas.SampleCmpLevelZero(g_shadow_cmp, uv, ndc.z);
    float s = 0.0f;
    s += g_light_atlas.SampleCmpLevelZero(g_shadow_cmp, uv + float2(-0.5f, -0.5f) * t, ndc.z);
    s += g_light_atlas.SampleCmpLevelZero(g_shadow_cmp, uv + float2( 0.5f, -0.5f) * t, ndc.z);
    s += g_light_atlas.SampleCmpLevelZero(g_shadow_cmp, uv + float2(-0.5f,  0.5f) * t, ndc.z);
    s += g_light_atlas.SampleCmpLevelZero(g_shadow_cmp, uv + float2( 0.5f,  0.5f) * t, ndc.z);
    return s * 0.25f;
}
float local_shadow(LocalLightGpu L, float3 world, float3 n, float3 l) {
    return local_shadow_taps(L, world, n, l, false);
}

// A light's bounce, instantly: a soft fill, l_fill.x of what the light puts
// at a distance of at least kFillNear (the fill is room-scale; the inverse
// square at the flame is not), wrapped round the normal, diffuse only. Rock
// bounces a quarter to a third of what lands on it in an enclosure; 0.2 is a
// little under. UNDER COVER the near field's probes carry a light's bounce
// (near_field.hlsl nf_hit, fine hits) and the fill steps aside
// (kFillUnderCover, by nf_cover): with both, a torch-lit tunnel at 23:00
// metered EV100 -0.65 against -0.90 for the probes alone and -0.94 for the
// fill alone before them. In the open the probes only copy the heightfield,
// which no local light reaches, so the fill stays -- and on leaves and
// grass, and since ADR-009 phase 3's second attempt inside a BUILDING,
// which left the near field and so has no probes to carry it.
//
// ITS VISIBILITY IS THE DIRECT LIGHT'S, and that is a change (2026-12-01).
// It used to be the light's shadow tested from a point moved TOWARDS the
// light by up to kFillReach -- eroding the fill's shadow inwards from its
// edges, which is what a bounce does, and as one tap at a fixed distance a
// hard edge 1.5 m inside the direct light's. Every campfire threw two
// shadows of everything: the real one, and a band of 20% light inside it
// with a straight edge of its own, LIGHTER THE NEARER IT CAME to the thing
// casting it. The sun never showed it because only a local light has this
// fill. Jittering the push turned that step into a ramp and the ramp was
// still backwards -- the light was still arriving from a direction with
// nothing in it to bounce off. The honest bounce into a wall's shadow comes
// from the LIT GROUND in front of the wall, which this term does not model
// at all; what it models well is the quarter of a light that reaches a
// surface turned away from it, and that needs no erosion.
//
// l_fill.y (the tuning panel's Lighting group, --fill-reach) puts the push
// back, jittered, for anyone who wants to look at it again; 0 is the
// shipped value and the fill then shares the direct light's own 2x2 PCF
// rather than taking a tap of its own, which is one lookup fewer.
// The DEFAULTS; the frame's are l_fill.xy, so they can be swept in play
// (the tuning panel's Lighting group, --local-fill and --fill-reach). A
// bounce has no ground truth in this engine, so they are dials.
static const float kLocalFill = 0.2f;
// Under cover the near field's probes carry a light's bounce (near_field.hlsl
// nf_hit), and the fill keeps only this share of itself there.
static const float kFillUnderCover = 0.0f;
static const float kFillNear = 1.5f;
static const float kFillReach = 0.0f;
// [0, 1), per point and per frame.
float fill_jitter(float3 p) {
    uint h = asuint(p.x) * 0x9E3779B1u ^ asuint(p.y) * 0x85EBCA77u ^ asuint(p.z) * 0xC2B2AE3Du;
    h ^= uint(l_shadow_frame.x) * 0x27D4EB2Fu;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12;
    return float(h & 0xFFFFFFu) * (1.0f / 16777216.0f);
}

// `vis` is the direct light's own visibility here; the fill takes it
// unless l_fill.y asks for the erosion back.
float3 local_fill_irradiance(LocalLightGpu L, float3 world, float3 n, float vis) {
    const float3 v = L.pos - world;
    const float d2 = max(dot(v, v), 1e-6f);
    const float d = sqrt(d2);
    const float3 l = v / d;
    const float x = d2 / (L.range * L.range);
    const float w = saturate(1.0f - x * x);
    if (w <= 0.0f) return float3(0.0f, 0.0f, 0.0f);
    float3 E = L.intensity * (w * w / max(d2, kFillNear * kFillNear));
    if (L.type > 0.5f) E *= smoothstep(L.cos_outer, L.cos_inner, dot(-l, L.spot_dir));
    if (l_fill.y > 0.0f) {
        // One tap: the erosion is soft; the direct light's 2x2 PCF here cost
        // 1.2 ms with 64 campfires.
        const float3 q = world + l * (min(l_fill.y, 0.5f * d) * fill_jitter(world));
        vis = local_shadow_taps(L, q, l, l, true);
    }
    return E * (l_fill.x * vis * (0.5f + 0.5f * dot(n, l)));
}

// Radiance from every local light in this pixel's cluster: direct, and its
// fill (diffuse, so the albedo over pi).
float3 local_lights(Surface s, float3 world, float4 clip) {
    // No lights this frame -- a uniform branch, the whole draw takes it --
    // and no cluster is read at all: walking by day, 2.26 -> 2.18 ms (L2: 2.10).
    if (l_cluster.w < 0.5f) return float3(0.0f, 0.0f, 0.0f);
    const uint c = cluster_of(world, clip);
    const uint n = g_cluster_n[c];
    float3 acc = float3(0.0f, 0.0f, 0.0f);
    const float fill = lerp(1.0f, kFillUnderCover, nf_cover(world));
    [loop] for (uint i = 0; i < n; ++i) {
        const LocalLightGpu L = g_lights[g_cluster_ix[c * kClusterMaxItems + i]];
        float3 l;
        const float3 E = light_illuminance(L, world, l);
        if (max(E.r, max(E.g, E.b)) <= 0.0f) continue;
        // One shadow lookup for both: the fill's visibility is the direct
        // light's, so a surface turned away from the light still costs the
        // same four taps the lit side does and no more.
        const float vis = local_shadow(L, world, s.n, l);
        if (fill > 0.0f) acc += s.albedo * (1.0f - s.metal) / kPi * (fill * local_fill_irradiance(L, world, s.n, vis));
        if (dot(s.n, l) <= 0.0f) continue;
        acc += direct_light(s, l, E, vis);
    }
    return acc;
}

// The same for leaves and blades: wrapped, and lit through.
float3 local_lights_leaf(float3 albedo, float3 n, float3 v, float wrap, float through,
                         float3 world, float4 clip) {
    if (l_cluster.w < 0.5f) return float3(0.0f, 0.0f, 0.0f);
    const uint c = cluster_of(world, clip);
    const uint cnt = g_cluster_n[c];
    float3 acc = float3(0.0f, 0.0f, 0.0f);
    [loop] for (uint i = 0; i < cnt; ++i) {
        const LocalLightGpu L = g_lights[g_cluster_ix[c * kClusterMaxItems + i]];
        float3 l;
        const float3 E = light_illuminance(L, world, l);
        if (max(E.r, max(E.g, E.b)) <= 0.0f) continue;
        const float vis = local_shadow(L, world, n, l);
        acc += leaf_light(albedo, n, v, l, E, wrap, through, vis);
        acc += albedo / kPi * local_fill_irradiance(L, world, n, vis);
    }
    return acc;
}

#endif
