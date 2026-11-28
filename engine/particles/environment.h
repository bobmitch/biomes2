#pragma once
// ---------------------------------------------------------------------------
// The particle substrate (ADR-008 decision 2, phase 1): what a particle,
// an ambient flake or a cell of smoke needs to know about the world it is
// in -- the wind here, whether it is under cover, whether a point is solid,
// and which way is out.
//
// Compiled as C++ AND HLSL, like water_wave.h, wind.h and tree_sway.h, for
// the reason those are: a second copy of a formula drifting from the first
// is this codebase's recurring bug. The CPU spawns and the GPU simulates,
// so both sides answer these questions about the same point in the same
// frame, and they must agree.
//
// WHAT IS SHARED, AND WHAT CANNOT BE. Three of the four queries read the
// near field's TEXTURES -- the 1 m occupancy, the per-column top surface,
// the sky-access distances -- and a texture fetch has no C++ spelling.
// `wind.h` could be shared whole because it is arithmetic all the way
// down; this cannot. So the split is:
//
//   SAMPLING   per language. The GPU loads `g_nf_occ`, `g_nf_top`,
//              `u_sky`; the CPU evaluates `worldgen::terrain_density` at
//              the same 1 m voxel, marches the same column, and asks the
//              same `SkyAccess` that fed the GPU its bytes. Both fill a
//              `PtEnvRaw`.
//   MEANING    shared, here. Everything that turns raw samples into an
//              answer -- the occupancy ramp, where the surface crosses,
//              how cover fades in, how daylight dies down a tunnel, how
//              the wind is sheltered -- is in this file and written once.
//
// That is the line worth holding. The raw numbers are a handful of fetches
// either side and hard to get wrong; the INTERPRETATION is where two
// implementations silently disagree, and it is all here.
//
// Every constant below is matched to an existing kernel, named in the
// comment beside it, because the substrate's whole job is to give the same
// answer the renderer already gives. `--env-probe` is the check.
//
// Presentation only: nothing here is upstream of the golden hash, so
// invariant 9 does not reach it and `exp` is allowed (nf_sky_access uses
// it, and matching that is the point).
// ---------------------------------------------------------------------------
#ifndef ENGINE_PARTICLES_ENVIRONMENT_H
#define ENGINE_PARTICLES_ENVIRONMENT_H

#ifdef __cplusplus
#define PT_FN inline
#include <cmath>
struct pt_float2 { float x, y; };
struct pt_float3 { float x, y, z; };
#define PT_F2 pt_float2
#define PT_F3 pt_float3
// An OUT parameter has to be spelled differently in the two languages and
// getting it wrong is SILENT: `T out[1]` decays to a pointer in C++ and
// works, while HLSL passes an array by value and the write never reaches
// the caller. That cost the sea its wave normal for a whole version (see
// water_wave.h's WW_OUT_F3). Same idiom here, same reason.
#define PT_OUT_F3 pt_float3&
#define PT_OUT_F float&
#define PT_IN_ENVP const PtEnvParams&
#define PT_IN_RAW const PtEnvRaw&
PT_FN float pt_saturate(float a) { return a < 0.0f ? 0.0f : (a > 1.0f ? 1.0f : a); }
PT_FN float pt_exp(float a) { return std::exp(a); }
PT_FN float pt_floor(float a) { return std::floor(a); }
PT_FN float pt_sqrt(float a) { return std::sqrt(a); }
PT_FN float pt_lerp(float a, float b, float t) { return a + (b - a) * t; }
PT_FN PT_F3 pt_mk3(float x, float y, float z) { pt_float3 v; v.x = x; v.y = y; v.z = z; return v; }
#else
#define PT_FN
#define PT_F2 float2
#define PT_F3 float3
#define PT_OUT_F3 out float3
#define PT_OUT_F out float
#define PT_IN_ENVP PtEnvParams
#define PT_IN_RAW PtEnvRaw
#define pt_saturate saturate
#define pt_exp exp
#define pt_floor floor
#define pt_sqrt sqrt
#define pt_lerp lerp
PT_FN float3 pt_mk3(float x, float y, float z) { return float3(x, y, z); }
#endif

#include "engine/render/wind.h"

// The flood's "no sky within the reach, or sealed" (sky_access.h kNoSky).
#define PT_NO_SKY 255.0f

// --- what a sampler fills ---------------------------------------------------
// The raw numbers at one point, however they were fetched. `known` says
// which the near field could answer: outside its 128 x 64 x 128 m volume
// nothing here is valid and a caller falls back to the open-air rule.
struct PtEnvRaw {
    float density;    // the field at the 1 m voxel, + edits. > 0 is rock.
    float top;        // the real top surface of this 1 m column, metres.
    float sky_dist;   // metres to open sky by path through air; PT_NO_SKY none.
    float known;      // 1 inside the near field's volume, 0 beyond it.
};

// The frame's constants. Everything a resolve needs that is not per point.
struct PtEnvParams {
    PT_F2 wind_dir;      // unit, the way the air MOVES (WeatherState::wind_dir)
    PT_F2 drift;         // metres the air has carried since t = 0
    float wind_speed;    // m/s, the mean at 10 m
    float gust;          // 0..1, how far gusts swing the speed
    float time;          // seconds, for the gust field's own evolution
    float sky_inv_l;     // 1 / sky_falloff_m (near_field.hlsl nf_sky.x)
    float cover_from;    // metres under the top surface where cover begins
    float cover_to;      // ...and where it is total
    float pad;
};

// Sensible defaults, so a caller that has no weather still gets an answer.
// cover_from / cover_to are the near field reader's own hand-over (hfgi.hlsli:
// it blends to the probes between 0.5 and 1.5 m under the real top surface),
// because "under cover" should mean the same thing to a particle as it does
// to the light falling on it.
PT_FN PtEnvParams pt_env_defaults() {
    PtEnvParams p;
    p.wind_dir.x = 1.0f; p.wind_dir.y = 0.0f;
    p.drift.x = 0.0f; p.drift.y = 0.0f;
    p.wind_speed = 0.0f;
    p.gust = 0.0f;
    p.time = 0.0f;
    p.sky_inv_l = 1.0f / 12.0f;   // archetypes.json underground.sky_falloff_m
    p.cover_from = 0.5f;
    p.cover_to = 1.5f;
    p.pad = 0.0f;
    return p;
}

// --- the shared meaning -----------------------------------------------------

// Occupancy from density, EXACTLY as cs_nf_occ writes it: density is about
// metres to the surface, positive in rock, and occupancy ramps across the
// metre round it so a sample sees a surface inside a voxel rather than a
// step at its edge. Solid is > 0.5, which is density > 0.
PT_FN float pt_occupancy(float density) { return pt_saturate(0.5f + density); }
PT_FN bool pt_solid(float density) { return density > 0.0f; }

// How far `y` lies under the real top surface of its column: negative above
// it, positive below. hfgi.hlsli's nf_depth returns p.y - top, so this is
// its sign flipped, which reads better for "how deep am I".
PT_FN float pt_depth_under(PT_IN_RAW raw, float y) { return raw.top - y; }

// How enclosed a point is: 0 under open sky, 1 with rock over it. A smooth
// ramp rather than a test, because a particle crossing a cave mouth should
// take the wind up gradually -- which is the whole reason this is asked per
// PARTICLE and not once per emitter with a raycast (ADR-008 decision 2).
PT_FN float pt_cover(PT_IN_ENVP prm, PT_IN_RAW raw, float y) {
    if (raw.known < 0.5f) return 0.0f;        // beyond the volume: open air's rule
    const float d = pt_depth_under(raw, y);
    const float t = (d - prm.cover_from) / (prm.cover_to - prm.cover_from);
    const float s = pt_saturate(t);
    return s * s * (3.0f - 2.0f * s);          // smoothstep
}

// How much of the open sky's light reaches this air, by the flood's path:
// exp(-path / L), 0 with none in the reach. nf_sky_access does the same
// arithmetic over the trilinear neighbours; this is one voxel's share of
// it, which is what a particle wants. 1 where nothing is known, so open air
// keeps the old rule exactly.
PT_FN float pt_sky_access(PT_IN_ENVP prm, PT_IN_RAW raw) {
    if (raw.known < 0.5f) return 1.0f;
    if (raw.sky_dist >= PT_NO_SKY) return 0.0f;
    return pt_exp(-raw.sky_dist * prm.sky_inv_l);
}

// The wind at a point, sheltered by what is over it. The gust field is
// `wind.h`'s, sampled at p - drift, so a gust crosses a meadow, a wood and
// the smoke standing in it at the same speed -- the one thing this header
// exists to guarantee. Horizontal: the field is 2D, and nothing in the
// engine models a vertical gust.
PT_FN PT_F3 pt_wind(PT_IN_ENVP prm, PT_IN_RAW raw, float px, float py, float pz) {
    const float g = wind_gust_at(px, pz, prm.wind_dir.x, prm.wind_dir.y,
                                 prm.gust, prm.drift.x, prm.drift.y, prm.time);
    const float s = prm.wind_speed * g * (1.0f - pt_cover(prm, raw, py));
    return pt_mk3(prm.wind_dir.x * s, 0.0f, prm.wind_dir.y * s);
}

// --- the way out ------------------------------------------------------------
// The escape direction: down the gradient of distance-to-sky, which is the
// route smoke takes once it cannot rise (ADR-008 decision 8). The six
// neighbour distances are a SAMPLING job, so they come in as arguments and
// this stays pure and shared.
//
// A neighbour at PT_NO_SKY (sealed, or past the reach) must not pull: it is
// not "very far to the sky", it is "no way out this way", and treating 255
// as a distance would aim smoke at the nearest wall. Such a neighbour is
// dropped, and with every one dropped there is no gradient and the caller
// is told so -- which is the sealed chamber, where filling is correct.
PT_FN bool pt_escape_dir(float dx_neg, float dx_pos, float dy_neg, float dy_pos,
                         float dz_neg, float dz_pos, float here, PT_OUT_F3 dir) {
    dir = pt_mk3(0.0f, 0.0f, 0.0f);
    if (here >= PT_NO_SKY) return false;       // nowhere to go from here
    float gx = 0.0f, gy = 0.0f, gz = 0.0f;
    bool any = false;
    // Each axis: the better of the two sides, as a drop from `here`. A
    // one-sided difference, because the other side is as often a wall.
    if (dx_neg < PT_NO_SKY && here - dx_neg > 0.0f) { gx -= here - dx_neg; any = true; }
    if (dx_pos < PT_NO_SKY && here - dx_pos > 0.0f) { gx += here - dx_pos; any = true; }
    if (dy_neg < PT_NO_SKY && here - dy_neg > 0.0f) { gy -= here - dy_neg; any = true; }
    if (dy_pos < PT_NO_SKY && here - dy_pos > 0.0f) { gy += here - dy_pos; any = true; }
    if (dz_neg < PT_NO_SKY && here - dz_neg > 0.0f) { gz -= here - dz_neg; any = true; }
    if (dz_pos < PT_NO_SKY && here - dz_pos > 0.0f) { gz += here - dz_pos; any = true; }
    if (!any) return false;
    const float len = pt_sqrt(gx * gx + gy * gy + gz * gz);
    if (len <= 0.0f) return false;
    dir = pt_mk3(gx / len, gy / len, gz / len);
    return true;
}

// --- one call for the common case -------------------------------------------
// What a particle asks each step. Filled from one PtEnvRaw, so a caller
// fetches once and gets every answer.
struct PtEnv {
    PT_F3 wind;        // m/s, sheltered
    float cover;       // 0 open sky .. 1 enclosed
    float occupancy;   // 0 air .. 1 rock, the ramp cs_nf_occ writes
    float sky_access;  // 1 open .. 0 sealed
    float depth;       // metres under the real top surface, negative above
    float known;       // 0: beyond the volume, the rest is the open-air rule
};

PT_FN PtEnv pt_env_resolve(PT_IN_ENVP prm, PT_IN_RAW raw,
                           float px, float py, float pz) {
    PtEnv e;
    e.known = raw.known;
    e.cover = pt_cover(prm, raw, py);
    e.occupancy = pt_occupancy(raw.density);
    e.sky_access = pt_sky_access(prm, raw);
    e.depth = raw.known < 0.5f ? 0.0f : pt_depth_under(raw, py);
    e.wind = pt_wind(prm, raw, px, py, pz);
    return e;
}

#endif  // ENGINE_PARTICLES_ENVIRONMENT_H
