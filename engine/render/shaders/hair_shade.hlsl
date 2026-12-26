// ---------------------------------------------------------------------------
// Strand hair: light, per point of a strand, and only the points a pixel saw
// (docs/adr-029 decisions 4 to 6).
//
// One fibre is Marschner's three paths (hair_bsdf.h). What reaches it has come
// through the hairs in the way, counted by marching the density volume towards
// each light: Poisson, so exp(-n) of it touched nothing and the rest was passed
// from hair to hair, dimmed and coloured by a_f each time and spread. What the
// hairs round it send back again is the local half of dual scattering (Zinke et
// al. 2008). Everything else that lights this world -- the sky and bounce, the
// cascades, the clouds, the clustered lights, a room's lamps, lightning -- comes
// through the functions every other surface uses.
// ---------------------------------------------------------------------------
#define NF_BLEND_VIS 1
#include "engine/render/shaders/shadow.hlsli"
#include "engine/render/shaders/scene_out.hlsli"
#include "engine/render/shaders/wet.hlsli"
#include "engine/render/shaders/flash.hlsli"
#include "engine/render/shaders/local_lights.hlsli"
#include "engine/render/shaders/cloud_shadow.hlsli"
#include "engine/render/shaders/hair_common.hlsli"
#include "engine/hair/hair_bsdf.h"

RWStructuredBuffer<float4> u_pos   : register(u1, space1);
RWStructuredBuffer<uint2>  u_shade : register(u5, space1);    // rgb as halves
RWStructuredBuffer<uint>   u_seen  : register(u6, space1);
Texture3D<float>           t_density : register(t62);
Texture2D<float>           t_clouds  : register(t60);

// Hairs crossed from p towards l, up to `reach` metres, in `steps` growing steps;
// `out_` where the volume ends along it.
float hairs_between(float3 p, float3 l, float reach, uint steps, float jit, out float out_) {
    const float side = h_grid.w * float(HAIR_GRID);
    const float3 hi = h_grid.xyz + side;
    const float3 inv = 1.0f / (abs(l) > 1e-5f ? l : float3(1e-5f, 1e-5f, 1e-5f));
    const float3 t3 = max((h_grid.xyz - p) * inv, (hi - p) * inv);
    out_ = max(min(t3.x, min(t3.y, t3.z)), 0.0f);
    const float end = min(out_, reach);
    const float m = 0.5f / float(HAIR_GRID);
    float n = 0.0f, a = 0.8f * h_grid.w;
    // Steps grow, so the near hair -- which decides the most -- is seen finest.
    [loop] for (uint k = 0u; k < steps; ++k) {
        const float f = float(k + 1u) / float(steps);
        const float b = lerp(0.8f * h_grid.w, end, f * f);
        if (b <= a) break;
        const float3 q = p + l * lerp(a, b, jit);
        const float3 u = clamp((q - h_grid.xyz) / side, m, 1.0f - m);
        n += t_density.SampleLevel(g_gi_linear, float3(u.xy, (u.z + float(h_n2.z)) * (1.0f / 8.0f)), 0.0f) * (b - a);
        a = b;
    }
    // A hair at a random lean shows pi / 4 of its length to a ray.
    return n * 0.785f * h_dial.x;
}

struct Fibre {
    float3 t, v;
    float3 sigma, af, back, colour;
    float  beta, shift, smoothness, wet, r_gain;
};

// Radiance to the eye per lux from direction l, through n hairs.
// `soft`: a variance, for a light that is not a point.
float3 scatter(Fibre F, float3 l, float n, float soft = 0.0f) {
    const float si = clamp(dot(F.t, l), -1.0f, 1.0f), so = clamp(dot(F.t, F.v), -1.0f, 1.0f);
    const float3 lp = l - si * F.t, vp = F.v - so * F.t;
    const float cp = dot(lp, vp) * rsqrt(max(dot(lp, lp) * dot(vp, vp), 1e-8f));
    const float ci = sqrt(max(1.0f - si * si, 0.0f));
    HbLobes a = hb_lobes(si, so, cp, F.beta, soft, F.shift, F.smoothness);
    HbLobes b = hb_lobes(si, so, cp, F.beta, soft + 0.03f + 0.035f * min(n, 8.0f), F.shift, F.smoothness * 0.4f);
    a.r *= F.r_gain;
    b.r *= F.r_gain;
    const float3 one = float3(hb_channel(a, F.sigma.x), hb_channel(a, F.sigma.y), hb_channel(a, F.sigma.z));
    const float3 wide = float3(hb_channel(b, F.sigma.x), hb_channel(b, F.sigma.y), hb_channel(b, F.sigma.z));
    const float direct = exp(-n);
    const float3 passed = max(exp(-n * (1.0f - F.af)) - direct, 0.0f);
    return ci * (direct * (one + F.back) + passed * 0.7f * (wide + 1.6f * F.back));
}

[numthreads(64, 1, 1)]
void cs_shade(uint3 grp : SV_GroupID, uint gi : SV_GroupIndex) {
    const uint x = (grp.y * 16384u + grp.x) * 64u + gi;
    const uint P = h_n.y, s = x / P, i = x - s * P;
    // Two ifs: || runs both sides, and a root buffer has no bounds -- a groom of
    // over a million points, dispatched in rows, read past its end and hung the GPU.
    if (s >= h_n.x) return;
    if (u_seen[x] != h_n2.w) return;
    const float3 p = u_pos[x].xyz;
    const float3 a = u_pos[x - min(i, h_n.w)].xyz, b = u_pos[x + min(P - 1u - i, h_n.w)].xyz;
    const float3 world = p + h_origin.xyz, rel = p + h_org_cam.xyz;
    Fibre F;
    F.t = normalize(b - a + 1e-7f);
    F.v = -normalize(rel);
    // ---- this strand's own colour, and the weather on it
    // Under water there is no film on it, and hair hardly shines: the step from
    // water to hair is an eighth of that from air.
    const float under = hair_under(p.y);
    F.wet = h_phys.z * (1.0f - 0.7f * under);
    const float r0 = hair_rand(s * 2u + 11u), r1 = hair_rand(s * 2u + 12u);
    const float var = exp2((r0 * 2.0f - 1.0f) * h_ab.w * 1.6f);
    const float grey = r1 < h_colour.w ? 0.12f : 1.0f;
    const float root = lerp(1.25f, 0.9f, float(i) / float(P - 1u));   // darker at the root, sun-bleached out
    const float mul_ = var * grey * root * lerp(1.0f, 1.45f, F.wet);
    F.sigma = h_sigma.rgb * mul_;
    F.colour = exp(log(max(h_colour.rgb, 0.002f)) * sqrt(mul_));
    F.af = clamp(exp(log(max(h_af.rgb, 1e-3f)) * lerp(1.0f, mul_, 0.8f)), 0.0f, 0.97f);
    const float rough = lerp(h_sigma.w, h_sigma.w * 0.6f, F.wet);
    F.beta = rough * rough;
    F.smoothness = 1.0f - rough;
    // No two hairs lie quite alike: a few degrees of its own breaks one hard band
    // of highlight into glints.
    F.shift = h_af.w + (hair_rand(s * 2u + 991u) - 0.5f) * 0.16f;
    F.r_gain = h_water.z * lerp(1.0f, 2.2f, F.wet) * lerp(1.0f, 0.15f, under);
    {
        // Local multiple scattering, one and three times back.
        const float3 f2 = F.af * F.af, d = 1.0f / max(1.0f - f2, 0.05f);
        const float3 ab = h_ab.rgb;
        F.back = min(ab * f2 * d + ab * ab * ab * f2 * d * d * d, 0.9f) * (0.7f / kPi) * lerp(1.0f, 0.45f, F.wet);
    }
    const float jit = 0.25f + 0.5f * hair_rand(x + 77u);
    float3 L = 0.0f;

    // ---- the key light: hair, then whatever stands past it
    const float reach = h_grid.w * float(HAIR_GRID);
    if (kSunDir.y > -0.05f) {
        float t;
        const float n = hairs_between(p, kSunDir, reach, 12u, jit, t);
        if (n < 24.0f) {
            const float sh = shadow_factor(world + kSunDir * t, kSunDir) *
                             cloud_shadow_at(t_clouds, g_gi_linear, h_cloud, kSunDir, world);
            if (sh > 0.0f) L += scatter(F, kSunDir, n) * kSunLux * sh;
        }
    }

    // ---- the sky and the ground's bounce, by which way out is nearest
    const float3 out_n = normalize(p - h_centre.xyz + F.v * 0.03f + float3(0.0f, 0.02f, 0.0f));
    float unused;
    const float n_out = hairs_between(p, out_n, 0.12f, 5u, jit, unused);
    const float n_up = hairs_between(p, normalize(out_n + float3(0.0f, 1.2f, 0.0f)), 0.12f, 4u, jit, unused);
    const float3 E = gi_diffuse(world, out_n, F.v) * h_room.x;
    const float n_sky = 0.5f * (n_out + n_up);
    const float3 open = 0.5f * (exp(-0.6f * n_sky * (1.0f - F.af)) + exp(-0.8f * n_sky));
    L += E * (1.0f / kPi) * open * (F.colour * h_dial.y + 0.035f * F.r_gain * exp(-n_out));
    // That is the same whichever way a strand lies, and with no sun it was all the
    // light there is: a dark cut-out under cloud, in shade, at dusk. So the same
    // light goes through the fibre as well, as one soft source where most of it comes
    // from: overhead, towards the brighter horizon, and towards the side this hair
    // faces. It is a share of what ARRIVES, so a cave stays dark. n_up's ray lies near
    // enough along it. The brighter horizon and not the key light: after sunset the
    // key is the moon, across the sky from the glow, and where the two are equal the
    // lean is nothing, so nothing jumps when one takes over from the other.
    if (h_sky.x > 0.0f) {
        const float under_key = gi_luma(l_sky_horizon_sun.rgb), across = gi_luma(l_sky_horizon_away.rgb);
        const float2 lean = l_sun_dir.xz * (0.9f * (under_key - across) /
                                            max((under_key + across) * length(l_sun_dir.xz), 1e-9f));
        const float3 from = normalize(out_n + float3(lean.x, 1.2f, lean.y));
        L += scatter(F, from, n_up, 0.02f) * E * h_sky.x;
    }

    // ---- a room's lamps, a flash
    if (max(h_room.y, max(h_room.z, h_room.w)) > 0.0f) L += scatter(F, h_lamp.xyz, n_out) * h_room.yzw;
    if (l_flash.w > 0.0f) {
        float3 l;
        const float3 fe = flash_at(world, l);
        L += fe * gi_sky_visibility(world, out_n) * scatter(F, l, hairs_between(p, l, reach, 6u, jit, unused));
    }

    // ---- the lights near by: torches, fires
    if (l_cluster.w > 0.5f) {
        const float4 c = mul(float4(rel, 1.0f), h_vp);
        const float2 ndc = c.xy / max(c.w, 1e-4f);
        const float4 clip = float4(clamp((ndc * float2(0.5f, -0.5f) + 0.5f) * l_cluster2.zw, 0.0f, l_cluster2.zw - 1.0f), 0.0f, 1.0f);
        const uint cl = cluster_of(world, clip);
        const uint cnt = min(g_cluster_n[cl], 12u);
        const float fill = lerp(1.0f, kFillUnderCover, nf_cover(world));
        // A flame is DRAWN to the eye by day, thousands of times its night self
        // (fire_glow), and what it casts is not: beside a torch that looks as bright
        // as ever, dark hair, which sends back a tenth of what skin does, showed
        // nothing. So on hair its light follows part of the way. 1 at night.
        const float day = pow(max(l_fire.x, 1.0f), h_sky.y);
        [loop] for (uint k = 0u; k < cnt; ++k) {
            const LocalLightGpu G = g_lights[g_cluster_ix[cl * kClusterMaxItems + k]];
            float3 l;
            const float3 Ei = light_illuminance(G, world, l) * (G.flame > 0.5f ? day : 1.0f);
            if (max(Ei.r, max(Ei.g, Ei.b)) <= 0.0f) continue;
            const float dist = length(G.pos - world);
            float t;
            const float n = hairs_between(p, l, 0.9f * dist, 7u, jit, t);
            // Its shadow map from where the ray is clear of the hair, which
            // casts into it too.
            const float vis = local_shadow_taps(G, world + l * min(t, 0.6f * dist), l, l, true);
            L += scatter(F, l, n) * Ei * vis;
            L += F.colour / kPi * open * (fill * local_fill_irradiance(G, world, out_n, vis) * (G.flame > 0.5f ? day : 1.0f));
        }
    }
    if (h_dial.z > 0.5f && h_dial.z < 1.5f) L = hair_rand(s + 5u) * float3(0.4f, 0.8f, 1.0f) * 2000.0f;
    L = min(L, kSceneMaxNits);
    u_shade[x] = uint2(f32tof16(L.r) | f32tof16(L.g) << 16, f32tof16(L.b));
}
