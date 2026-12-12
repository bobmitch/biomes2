// ---------------------------------------------------------------------------
// The atmosphere's per-frame tables (ADR-004 L2, Hillaire 2020):
//
//   cs_sky_view  the whole sky round the camera, 192 x 108, world azimuth by
//                zenith angle (atmosphere.h): what the post chain draws behind
//                everything, sun and moon included.
//   cs_aerial    32 x 32 x 32 froxels of in-scattered light and transmittance
//                along each view ray, out to the far plane on a square-root
//                spacing: the haze between the camera and every surface,
//                applied in the post chain's composite.
//
// The static tables -- transmittance and multiple scattering -- are built on
// the CPU by the same atmosphere_march.h and uploaded; sampling them here
// uses the same parameterisation, so the two sides cannot drift.
// ---------------------------------------------------------------------------

#include "engine/render/atmosphere.h"

cbuffer AtmosphereConstants : register(b0) {
    row_major float4x4 inv_view_proj;   // camera-relative: clip to a point relative to cam_pos
    float3 cam_pos;   float cam_alt_km;
    float3 sun_dir;   float far_plane;
    float3 sun_lux;   float pad0;     // at the top of the atmosphere
    float3 moon_dir;  float pad1;
    float3 moon_lux;  float pad2;
    float4 haze_far;  // the far terrain shadow's map (far_shadow.h): corner x, z, extent; w > 0.5 shadow the KEY light's air
    float4 hfog_a;    // the exploration fog (haze.hlsli), for the haze's terrain shadow (u_hs)
    float4 hfog_b;
};

Texture2D<float4>   g_trans : register(t0);
Texture2D<float4>   g_ms    : register(t1);
Texture2D<float2>   g_top   : register(t2);   // far_shadow.hlsl: the terrain shadow's top over each column
RWTexture2D<float4> u_sky   : register(u0);
RWTexture3D<float4> u_ap    : register(u1);
// The haze's terrain shadow (haze.hlsli's height_fog_shadowed): to each
// slice's far side, the exploration fog's in-scatter weight (T before less T
// after) that lies in the terrain's shadow -- x nearer than hfog_b.w, where
// the fog takes the horizon's mean, y beyond it.
RWTexture3D<float2> u_hs    : register(u2);
SamplerState        g_lin   : register(s0);

float3 atm_sample_transmittance(float r, float mu) {
    float u, v;
    atm_trans_uv(r, mu, u, v);
    return g_trans.SampleLevel(g_lin, float2(u, v), 0).rgb;
}

float3 atm_sample_ms(float r, float mu_s) {
    const float u = saturate(mu_s * 0.5f + 0.5f);
    const float v = saturate((r - kAtmGround) / (kAtmTop - kAtmGround));
    return g_ms.SampleLevel(g_lin, float2(u, v), 0).rgb;
}

#include "engine/render/atmosphere_march.h"
#include "engine/render/shaders/haze_shadow.hlsli"
#include "engine/render/shaders/hfog_tau.hlsli"

// atm_integrate's one step with the KEY light's single scattering scaled by
// `vis`, the terrain's shadow on the air there (haze_shadow.hlsli): the
// multiple-scattering term is the sky's light and stays. pad0 says which
// light is the key (0 the sun, 1 the moon). Only the aerial volume takes
// it; the sky view and the CPU's march (--sky-report) are unshadowed.
float3 atm_light_source_vis(float3 p, float r, float3 d, AtmMedium m, float3 ldir, float3 lux, float vis) {
    const float3 up = p / r;
    const float mu_l = dot(up, ldir);
    const float3 Tl = atm_sample_transmittance(r, mu_l) * atm_planet_visibility(r, mu_l);
    const float c = dot(d, ldir);
    const float3 single = Tl * (m.scat_r * atm_phase_rayleigh(c) + m.scat_m * atm_phase_mie(c));
    const float3 multi = atm_sample_ms(r, mu_l) * (m.scat_r + m.scat_m);
    return lux * (single * vis + multi);
}

AtmState atm_step_vis(AtmState s, float3 o, float3 d, float t0, float t1, AtmLights lights, float vis) {
    const float dt = t1 - t0;
    const float3 p = o + d * (t0 + 0.3f * dt);
    const float r = length(p);
    const AtmMedium m = atm_medium(max(r - kAtmGround, 0.0f));
    const float v0 = pad0 < 0.5f ? vis : 1.0f, v1 = pad0 < 0.5f ? 1.0f : vis;
    const float3 S = atm_light_source_vis(p, r, d, m, lights.dir0, lights.lux0, v0) +
                     atm_light_source_vis(p, r, d, m, lights.dir1, lights.lux1, v1);
    const float3 ext = max(m.ext, 1e-7f);
    const float3 Ts = exp(-ext * dt);
    s.L += s.T * (S - S * Ts) / ext;
    s.T *= Ts;
    return s;
}

AtmLights frame_lights() {
    AtmLights l;
    l.dir0 = sun_dir;  l.lux0 = sun_lux;
    l.dir1 = moon_dir; l.lux1 = moon_lux;
    return l;
}

[numthreads(8, 8, 1)]
void cs_sky_view(uint3 id : SV_DispatchThreadID) {
    if (id.x >= uint(kAtmSkyW) || id.y >= uint(kAtmSkyH)) return;
    const float r = kAtmGround + cam_alt_km;
    const float2 uv = (float2(id.xy) + 0.5f) / float2(kAtmSkyW, kAtmSkyH);
    const float3 d = atm_sky_dir(uv.x, uv.y, r);
    const AtmState s = atm_march(float3(0.0f, r, 0.0f), d, 30, frame_lights(), false);
    u_sky[id.xy] = float4(s.L, 1.0f);
}

static const uint kApSize = 32;

[numthreads(8, 8, 1)]
void cs_aerial(uint3 id : SV_DispatchThreadID) {
    if (id.x >= kApSize || id.y >= kApSize) return;
    const float2 uv = (float2(id.xy) + 0.5f) / float(kApSize);
    const float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    const float4 h = mul(float4(ndc, 1.0f, 1.0f), inv_view_proj);
    const float3 d = normalize(h.xyz / h.w);
    const float r = kAtmGround + cam_alt_km;
    const float3 o = float3(0.0f, r, 0.0f);
    const AtmLights lights = frame_lights();
    AtmState s = atm_state();
    float t0 = 0.0f;
    float2 hs = float2(0.0f, 0.0f);
    float Tf = 1.0f;   // the exploration fog's transmittance to t0
    for (uint k = 0; k < kApSize; ++k) {
        // Slice k ends at far * ((k + 1) / 32)^2: fine near the camera, where
        // a slice is a few metres, coarse at the horizon, where the haze is.
        const float f = float(k + 1) / float(kApSize);
        const float t1 = far_plane * f * f / 1000.0f;   // km
        if (haze_far.w > 0.5f) {
            // The terrain's shadow on this slice's air, at its middle -- for
            // the atmosphere's own in-scatter, and for the exploration fog's.
            const float tm = 500.0f * (t0 + t1);   // m
            const float vis = haze_air_lit_at(g_top, g_lin, haze_far, cam_pos + d * tm);
            s = atm_step_vis(s, o, d, t0, t1, lights, vis);
            const float T1 = exp(-min(hfog_tau(cam_pos, d, t1 * 1000.0f), 60.0f));
            const float w = (Tf - T1) * (1.0f - vis);
            if (tm < hfog_b.w) hs.x += w;
            else hs.y += w;
            Tf = T1;
        } else {
            s = atm_integrate(s, o, d, t0, t1, 1, lights, false);
        }
        t0 = t1;
        u_ap[uint3(id.xy, k)] = float4(s.L, dot(s.T, float3(1.0f, 1.0f, 1.0f) / 3.0f));
        u_hs[uint3(id.xy, k)] = hs;
    }
}
