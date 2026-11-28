// ---------------------------------------------------------------------------
// The substrate's parity probe (ADR-008 phase 1), the HLSL half of
// `engine.exe --env-probe`.
//
// It does nothing but call `environment.h`'s shared functions on cases the
// CPU hands it, and write what they returned. The C++ side runs the SAME
// functions on the SAME cases and compares, which is the only way to know
// that a header compiled by two compilers means one thing. Getting that
// wrong is silent -- the out-parameter trap in water_wave.h cost the sea
// its wave normal for a version, and it did not look broken.
//
// No textures and no world here on purpose: sampling is per language and
// is not what this checks (see environment.h's preamble). The raw values
// arrive in the case, so every branch -- open air, under cover, sealed,
// beyond the volume -- can be reached exactly rather than hunted for in a
// real world.
// ---------------------------------------------------------------------------
#include "engine/particles/environment.h"

// Must match PtEnvCase in env_probe.cpp, field for field. All floats, a
// multiple of four, so the two languages cannot disagree about packing.
struct EnvCase {
    float4 wind_dir_drift;     // wind_dir.xy, drift.xy
    float4 speed_gust_t_invl;  // wind_speed, gust, time, sky_inv_l
    float4 cover_pad;          // cover_from, cover_to, pad, pad
    float4 raw;                // density, top, sky_dist, known
    float4 point_pad;          // px, py, pz, pad
};

// Must match PtEnvOut in env_probe.cpp.
struct EnvOut {
    float4 wind_cover;         // wind.xyz, cover
    float4 occ_sky_depth_known;
};

StructuredBuffer<EnvCase>   g_cases : register(t0);
RWStructuredBuffer<EnvOut>  u_out   : register(u0);

cbuffer Probe : register(b0) { uint g_count; uint3 g_pad; }

[numthreads(64, 1, 1)]
void cs_env_probe(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_count) return;
    const EnvCase c = g_cases[id.x];

    PtEnvParams prm;
    prm.wind_dir = c.wind_dir_drift.xy;
    prm.drift    = c.wind_dir_drift.zw;
    prm.wind_speed = c.speed_gust_t_invl.x;
    prm.gust       = c.speed_gust_t_invl.y;
    prm.time       = c.speed_gust_t_invl.z;
    prm.sky_inv_l  = c.speed_gust_t_invl.w;
    prm.cover_from = c.cover_pad.x;
    prm.cover_to   = c.cover_pad.y;
    prm.pad        = 0.0f;

    PtEnvRaw raw;
    raw.density  = c.raw.x;
    raw.top      = c.raw.y;
    raw.sky_dist = c.raw.z;
    raw.known    = c.raw.w;

    const PtEnv e = pt_env_resolve(prm, raw, c.point_pad.x, c.point_pad.y, c.point_pad.z);

    EnvOut o;
    o.wind_cover = float4(e.wind, e.cover);
    o.occ_sky_depth_known = float4(e.occupancy, e.sky_access, e.depth, e.known);
    u_out[id.x] = o;
}

// The escape gradient is an out-parameter function, which is exactly the
// shape that broke silently once before, so it gets its own entry point
// rather than riding along in the one above.
struct EscCase {
    float4 neg;    // dx_neg, dy_neg, dz_neg, here
    float4 pos;    // dx_pos, dy_pos, dz_pos, pad
};
struct EscOut {
    float4 dir_found;   // dir.xyz, 1 if a gradient was found
};

StructuredBuffer<EscCase>  g_esc     : register(t1);
RWStructuredBuffer<EscOut> u_esc_out : register(u1);

[numthreads(64, 1, 1)]
void cs_esc_probe(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_count) return;
    const EscCase c = g_esc[id.x];
    float3 dir;
    const bool found = pt_escape_dir(c.neg.x, c.pos.x, c.neg.y, c.pos.y,
                                     c.neg.z, c.pos.z, c.neg.w, dir);
    EscOut o;
    o.dir_found = float4(dir, found ? 1.0f : 0.0f);
    u_esc_out[id.x] = o;
}
