// ---------------------------------------------------------------------------
// Forage plants (engine/props/forage.h): layer 10's berry plants, instanced
// on the terrain's root signature after the rocks, as the mushrooms are --
// the frame's constants, the shadow table and the local lights already
// bound, the instance range at root SRV t0.
//
// Leaves, stalks, sepals and petals are lit as leaves are (wrapped, lit
// through, trees.hlsl's leaf_light); a berry and a flower's middle by the
// ordinary BRDF, a berry glossy and seeded. Every piece double sided: the
// normal is turned to the eye. A dithered fade over the last 15% of the draw
// distance, flat, as the rocks fade.
// ---------------------------------------------------------------------------

#include "engine/render/shaders/shadow.hlsli"
#include "engine/render/shaders/scene_out.hlsli"
#include "engine/render/shaders/motion.hlsli"
#include "engine/render/shaders/flash.hlsli"
#include "engine/render/shaders/local_lights.hlsli"
#include "engine/render/shaders/wet.hlsli"
#include "engine/render/shaders/scan.hlsli"   // a sapling's and a branch's bark

cbuffer MeshConstants : register(b0) {
    row_major float4x4 view_proj;
    float3 cam_pos;  float far_plane;
    float  wire;     float slot_vertices;
    float  mesh_debug;
    float  texture_mode;
};

struct ForageInst {
    float3 pos;  float scale;
    float4 rot;               // quaternion
    float3 tint; float fade;  // the leaves' tint; the draw distance, flat metres
    float4 sway;              // crown displacement x, z (world m) at model height z; w the bark's scan row
    float2 prev_sway;         // ... and its x, z LAST frame (motion vectors)
    float2 prev_pad;
};
StructuredBuffer<ForageInst> g_forage : register(t0);

struct VSIn {
    float3 pos  : POSITION;
    float3 nrm  : NORMAL;
    float2 uv   : TEXCOORD0;
    float  kind : TEXCOORD1;
    float3 col  : COLOR0;
};

struct VSOut {
    float4 clip  : SV_Position;
    float3 world : TEXCOORD0;
    float3 nrm   : TEXCOORD1;
    float2 uv    : TEXCOORD2;
    nointerpolation float kind : TEXCOORD3;
    float3 col   : TEXCOORD4;
    nointerpolation float fade : TEXCOORD5;
    nointerpolation float2 bk  : TEXCOORD6;   // the plant's scale, its bark's scan row
    float4 mv_now  : TEXCOORD7;   // motion vectors (motion.hlsli)
    float4 mv_prev : TEXCOORD8;
    float3 own     : TEXCOORD9;   // where on the plant it is, in metres of its own
};

float3 pore_hash(float3 p) {
    p = frac(p * float3(0.1031f, 0.1030f, 0.0973f));
    p += dot(p, p.yxz + 33.33f);
    return frac((p.xxy + p.yxx) * p.zyx);
}
// How near the middle of a pore: 1 there, 0 past its rim; cells of one unit.
float pores(float3 p) {
    const float3 c = floor(p);
    float best = 9.0f;
    [loop] for (int k = 0; k < 27; ++k) {
        const float3 q = c + float3(k % 3, (k / 3) % 3, k / 9) - 1.0f;
        const float3 d = q + 0.15f + 0.7f * pore_hash(q) - p;
        best = min(best, dot(d, d) / (0.35f + 0.65f * frac(q.x * 0.37f + q.z * 0.71f + q.y * 0.53f)));
    }
    return saturate(1.15f - best * 3.6f);
}

float3 qrot(float4 q, float3 v) {
    const float3 t = 2.0f * cross(q.xyz, v);
    return v + q.w * t + cross(q.xyz, t);
}

// A 4 x 4 ordered dither, by arithmetic (no indexed array: CLAUDE.md).
float forage_dither(float2 px) {
    const uint x = uint(px.x) & 3u, y = uint(px.y) & 3u;
    const uint lo = 2u * ((x ^ y) & 1u) + (y & 1u);
    const uint hi = 2u * (((x ^ y) >> 1u) & 1u) + ((y >> 1u) & 1u);
    return (float(4u * lo + hi) + 0.5f) / 16.0f;
}

VSOut vs_forage(VSIn v, uint iid : SV_InstanceID) {
    const ForageInst m = g_forage[iid];
    VSOut o;
    o.world = m.pos + qrot(m.rot, v.pos * m.scale);
    float3 was = o.world;
    // THE BEND (Forage::plant_sway): the crown's displacement, taken by each
    // vertex as the square of its height up the model -- a stem bends from
    // its foot -- and dropped a little so the stem keeps its length. Last
    // frame's bend the same way, for the motion vectors.
    if (m.sway.z > 0.0f) {
        const float f = saturate(v.pos.y / m.sway.z);
        const float2 d = m.sway.xy * (f * f);
        o.world.xz += d;
        o.world.y -= 0.5f * dot(d, d) / max(m.sway.z * m.scale, 0.1f);
        const float2 dp = m.prev_sway * (f * f);
        was.xz += dp;
        was.y -= 0.5f * dot(dp, dp) / max(m.sway.z * m.scale, 0.1f);
    }
    o.mv_now = motion_clip_now(o.world - cam_pos);
    o.mv_prev = motion_clip_prev(was - cam_pos);
    o.nrm = qrot(m.rot, v.nrm);
    o.clip = mul(float4(o.world, 1.0f), view_proj);
    o.uv = v.uv;
    o.kind = v.kind;
    // Leaves and stalks take the plant's own tint; berries and flowers keep
    // theirs; bark a little of it, so no two branches are quite alike.
    o.col = v.kind < 1.5f || abs(v.kind - 3.0f) < 0.5f || v.kind > 7.5f ? v.col * m.tint
          : v.kind > 5.5f ? v.col * lerp(1.0f, m.tint, 0.5f) : v.col;
    o.fade = m.fade;
    o.bk = float2(m.scale, m.sway.w);
    o.own = v.pos * m.scale;
    return o;
}

SceneOut ps_forage(VSOut i) {
    const float fade = saturate((i.fade - length(cam_pos.xz - i.world.xz)) / (0.15f * i.fade));
    clip(fade - forage_dither(i.clip.xy));

    const float3 v = normalize(cam_pos - i.world);
    float3 n = normalize(i.nrm);
    if (dot(n, v) < 0.0f) n = -n;   // double sided
    const float3 ng = n;
    float3 albedo = i.col;
    float rough = 0.6f;
    const int kind = int(i.kind + 0.5f);
    if (kind == 0) {
        // A leaflet: a paler midrib and veins, darker towards the edge.
        const float across = abs(i.uv.x);
        const float vein = saturate(1.0f - across * 12.0f) + 0.35f * saturate(1.0f - abs(frac(i.uv.y * 4.0f + across * 2.0f) - 0.5f) * 10.0f) * (1.0f - across);
        albedo *= lerp(1.05f, 0.82f, across) * (1.0f + 0.25f * vein);
        rough = 0.55f;
    } else if (kind == 8) {
        // A SAPLING'S LEAF: its TEETH cut into the margin (uv.x is -1..1
        // across, uv.y 0..1 along), a pale midrib and paired side veins
        // curving out to the edge, darker and glossier on top, paler
        // underneath -- the face the geometry calls up is the top.
        const float across = abs(i.uv.x);
        const float saw = frac(i.uv.y * 11.0f + across * 0.6f);
        const float tooth = 0.16f * saw * saturate(i.uv.y * 5.0f) * saturate((1.0f - i.uv.y) * 6.0f);
        clip(1.0f - across - tooth);
        const float mid = saturate(1.0f - across * 16.0f);
        const float side = saturate(1.0f - abs(frac(i.uv.y * 6.0f - across * 1.6f) - 0.5f) * 9.0f) *
                           (1.0f - across) * saturate(i.uv.y * 8.0f);
        const bool top = dot(normalize(i.nrm), v) >= 0.0f;
        albedo *= lerp(1.0f, 0.85f, across * across) * (1.0f + 0.35f * mid + 0.18f * side);
        if (!top) albedo = lerp(albedo, dot(albedo, float3(0.3f, 0.6f, 0.1f)).xxx, 0.25f) * 1.25f;
        rough = top ? 0.42f : 0.7f;
    } else if (kind == 2) {
        // A berry: glossy, its seeds in offset rows, paler towards the shoulder.
        const float rows = 7.0f;
        const float2 g = float2(i.uv.x * 11.0f + 0.5f * floor(i.uv.y * rows), i.uv.y * rows);
        const float2 c = frac(g) - 0.5f;
        const float seed = saturate(1.0f - length(c * float2(1.0f, 1.3f)) * 5.0f) * saturate(i.uv.y * 6.0f);
        albedo = lerp(albedo * lerp(0.75f, 1.0f, saturate(i.uv.y * 3.0f)), float3(0.80f, 0.62f, 0.22f), seed);
        rough = lerp(0.28f, 0.6f, seed);
    } else if (kind == 5) {
        rough = 0.7f;
    } else if (kind == 6 && i.bk.y >= 0.0f) {
        // BARK FROM THE SCAN (forage.h kBarkScan), wrapped round the tube in
        // metres: uv.x the way round times its circumference (the kind's
        // fraction is the radius), uv.y along. Its normal through the
        // derivative frame, as the trees' bark (trees.hlsl bark_scan).
        const ScanMaterial sm = g_scan_mat[uint(i.bk.y)];
        if (sm.ground_layer >= 0.0f) {
            const float r = max(i.kind - 6.0f, 0.001f);
            float2 t2 = float2(i.uv.x * 6.2832f * r, i.uv.y) * (i.bk.x * sm.ground_inv_tile);
            const float3 dp1 = ddx(i.world), dp2 = ddy(i.world);
            const float2 du1 = ddx(t2), du2 = ddy(t2);
            const float3 dp2p = cross(dp2, ng), dp1p = cross(ng, dp1);
            const float3 T = dp2p * du1.x + dp1p * du2.x;
            const float3 B = dp2p * du1.y + dp1p * du2.y;
            const float4 a = g_scan_a.SampleGrad(g_scan_samp, float3(t2, sm.ground_layer), du1, du2);
            const float4 b = g_scan_b.SampleGrad(g_scan_samp, float3(t2, sm.ground_layer), du1, du2);
            albedo *= a.rgb * sm.ground_tint;
            rough = b.z;
            if (dot(T, T) > 1e-20f && dot(B, B) > 1e-20f) {
                const float2 tn = b.xy * 2.0f - 1.0f;
                const float inv = rsqrt(max(max(dot(T, T), dot(B, B)), 1e-20f));
                const float3 q = T * inv * tn.x + B * inv * tn.y + ng * sqrt(saturate(1.0f - dot(tn, tn)));
                if (dot(q, q) > 1e-8f) n = normalize(q);
            }
        } else {
            rough = 0.85f;
        }
    } else if (kind == 6) {
        // Bark: fine grain along the wood (uv.y in nominal metres), a little
        // darker in the furrows round it.
        const float grain = sin(i.uv.y * 260.0f + sin(i.uv.x * 6.2832f * 3.0f) * 2.0f);
        const float furrow = abs(frac(i.uv.x * 5.0f) - 0.5f);
        albedo *= (0.86f + 0.10f * grain) * lerp(0.82f, 1.05f, furrow * 2.0f);
        rough = 0.85f;
    } else if (kind == 7) {
        // A loose stone: mottled and speckled over its own surface (uv is
        // the vertex's place on the stone), a little lichen on its top.
        const float2 q = i.uv;
        const float mott = sin(q.x * 1.7f + sin(q.y * 2.3f)) * sin(q.y * 1.9f + sin(q.x * 1.3f));
        const float speck = frac(sin(dot(floor(q * 6.0f), float2(12.9898f, 78.233f))) * 43758.5453f);
        albedo *= (0.88f + 0.12f * mott) * (speck > 0.92f ? 1.18f : speck < 0.08f ? 0.82f : 1.0f);
        const float lichen = saturate((ng.y - 0.55f) * 3.0f) * saturate(mott * 1.5f - 0.2f);
        albedo = lerp(albedo, float3(0.30f, 0.33f, 0.18f), 0.45f * lichen);
        rough = 0.8f;
    }
    if (kind == 9) {
        // A SPONGE: pores of two sizes all over it, each a small dark pit with
        // its rim caught by the light; gone into their mean with distance. uv.x
        // is how open it is there (dark in a mouth), uv.y 1 on a fresh cut.
        const float foot = length(fwidth(i.own));
        const float k1 = saturate(1.6f - foot * 130.0f), k2 = saturate(1.6f - foot * 330.0f);
        float pit = 0.34f * (1.0f - k1) + 0.14f * (1.0f - k2);
        if (k1 > 0.0f) {
            const float e = 0.0012f;
            const float a = pores(i.own * 62.0f);
            const float2 w = float2(pores((i.own + ddx(i.own) * (e / max(length(ddx(i.own)), 1e-6f))) * 62.0f),
                                    pores((i.own + ddy(i.own) * (e / max(length(ddy(i.own)), 1e-6f))) * 62.0f)) - a;
            n = normalize(n + k1 * 0.9f * (normalize(ddx(i.world)) * w.x + normalize(ddy(i.world)) * w.y));
            pit += k1 * a;
        }
        if (k2 > 0.0f) pit += 0.45f * k2 * pores(i.own * 165.0f + 7.0f);
        albedo *= (1.0f - 0.78f * saturate(pit) * (1.0f - 0.5f * i.uv.y)) * lerp(0.12f, 1.0f, i.uv.x);
        // Soft at its edges, as anything of fine fibres is.
        const float side = 1.0f - saturate(dot(ng, v));
        albedo *= 1.0f + 0.55f * side * side;
        rough = 0.92f;
    }
    const float wet = kind == 9 ? 0.0f : wet_at(i.world, ng);
    float3 ns = n;
    wet_surface(albedo, rough, ns, ng, kind == 2 ? 0.1f : kind == 6 ? 0.6f : kind == 7 ? 0.3f : 0.5f, wet);
    // (kind 8, a sapling's leaf, is lit as a leaf below with the rest)

    const float lam = dot(ng, kSunDir);
    const float sh = shadow_factor(i.world, ng) * saturate(abs(lam) * 10.0f + 0.2f);
    const Surface s = make_surface(albedo, rough, ns, v);
    float3 direct, local;
    if (kind == 2 || kind == 5 || kind == 6 || kind == 7 || kind == 9) {
        direct = sun_light(s, lam > 0.0f ? sh : 0.0f);
        local = local_lights(s, i.world, i.clip);
    } else {
        direct = leaf_sun_light(albedo, ns, v, 0.35f, 0.5f, sh);
        local = local_lights_leaf(albedo, ns, v, 0.35f, 0.5f, i.world, i.clip);
    }
    SceneOut so = scene_out(direct, ambient_light(s, i.world) + local + flash_light(s, i.world),
                            i.world, cam_pos, far_plane, kind == 2 || kind == 6 || kind == 7 || kind == 9 ? 1.0f : 0.3f,
                            kind == 7 || kind == 9 ? 1.0f : 0.7f);
    so.motion = motion_uv(i.mv_now, i.mv_prev);
    return so;
}
