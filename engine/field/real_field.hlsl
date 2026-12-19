// ---------------------------------------------------------------------------
// M1: the caller's side of the field function, for the GPU.
//
// ADR-001 draws the line here. The field function itself is shared source and
// arrives through the include below unmodified; WHICH cells, river segments
// and entrance shafts are near a point is a spatial-index question, and an
// index is a vector of vectors on the CPU and a prefix-sum offset array plus a
// flat item array here. The same job worldgen/world.cpp does, against the same
// buffers, written twice because the two machines index differently.
//
// Everything in this file is HLSL only and is NOT part of the dialect.
// ---------------------------------------------------------------------------
#ifndef ENGINE_REAL_FIELD_HLSL
#define ENGINE_REAL_FIELD_HLSL

// The cbuffer comes FIRST since v40: field.h's mountains read each massif
// through WG_MOUNTAIN_FETCH, defined below from these constants.
cbuffer WorldConstants : register(b1) {
    float w_radius;
    float w_continent_freq;
    int   w_continent_octaves;
    float w_centre_floor;

    float w_edge_drop;
    float w_sea_level;
    float w_land_offset;
    float w_danger_w;

    float w_danger_freq;
    int   w_danger_octaves;
    float w_warp_amp;
    float w_warp_freq;

    float w_continent_scale;
    float w_biome_freq;
    float w_blend_width;
    float w_overhang_freq;

    float w_overhang_scale;
    float w_cave_freq;
    float w_cave_carve;
    float w_entrance_falloff;

    uint  w_s_cont, w_s_dang, w_s_wx, w_s_wz;
    uint  w_s_height, w_s_overhang, w_s_cave, w_s_entrance;

    int   w_cell_buckets;
    float w_cell_bucket_size;
    int   w_river_grid;
    float w_river_bin_size;

    int   w_entrance_grid;
    float w_entrance_bin_size;
    int   w_cell_count;
    int   w_biome_count;

    float w_detail_period;
    int   w_detail_octaves;
    float w_detail_gain;
    uint  w_s_detail;
    float w_detail_fine_period;
    int   w_detail_fine_octaves;
    uint  w_s_detail_fine;
    float w_rough_period;

    // Layer 0 prototype (docs/worldgen-design.md, "Layer 0, proposed"), this
    // seed's values: draws made, and w_land_offset is the knee's if it bit.
    float w_fine_freq;
    int   w_fine_octaves;
    float w_fine_weight;
    float w_fine_regime;

    float w_regime_freq;
    int   w_regime_octaves;
    float w_regime_mean;
    float w_regime_amp;

    int   w_regime_on;
    float w_shelf_depth;
    float w_shelf_width;
    float w_shelf_regime;

    uint  w_s_fine;
    uint  w_s_regime;
    float w_cave_wall_amp;    // placed caves' wall noise, metres (0 = none)
    float w_cave_wall_freq;

    // ADR-015: the Olympus centre and this seed's solved ring.
    float w_centre_radius;
    float w_dome_amp;
    float w_r_wall_m;
    float w_wall_half_width;

    float w_wall_taper;
    float w_wall_crest;    // the seed's solved crest, metres above sea level
    float w_wall_wander;   // v27: plan wander amplitude, 0 = a true circle
    int   w_danger_invert;

    float w_r_land;
    float w_wall_wander_period;
    float w_wall_crest_noise;
    float w_wall_crest_period;

    // v29: the ring's 3D face, read by wall_face_carve in the density alone.
    uint  w_s_wall;
    float w_wall_face_relief;
    float w_wall_face_period;
    float w_wall_face_stretch;

    float w_wall_face_keep;
    int   w_wall_face_octaves;
    float w_wall_strata_m;
    float w_wall_strata_period;

    float w_wall_strata_tilt;
    float w_wall_talus_rise;
    float w_wall_talus_run;
    float w_wall_talus_curve;

    float w_wall_talus_vary;
    // ADR-021 phase 2: the land's own edge and the regime's radial bias.
    float w_land_edge;
    float w_inv_ring_r2;
    float w_regime_bias_centre;

    float w_regime_bias_outer;
    float w_regime_bias_inner_t;
    float w_regime_bias_outer_t;
    float w_regime_bias_rim_t;

    // ADR-021 decision 4 (revised), v40: the seed's massifs (MountainParams).
    int   w_mt_count;
    int   w_mt_boss;
    float w_mt_scale;
    float w_mt_warp;

    float w_mt_spur_k;
    float w_mt_spur_depth;
    float w_mt_crag;
    float w_mt_crag_period;

    float w_mt_land_margin;
    uint  w_mt_seed;
    float w_strata_period;   // ADR-021 6e
    float w_strata_tilt;

    float w_detail_land;
    float w_l0_fine_centre, w_l0_sea_bias, w_l0_sea_t0;   // v51 (were w_dl_pad0..2)

    float4 w_mt_a[32];   // cx, cz, h, rb
    float4 w_mt_b[32];   // ax, az, e, asym
};

#define WG_MOUNTAIN_A(i) w_mt_a[i]
#define WG_MOUNTAIN_B(i) w_mt_b[i]

#include "worldgen/shaders/field.h"

// The CPU's worldgen::wall_params, rebuilt from the constants. One place on
// this side too, for the same reason it is one place on the other.
WallParams real_wall_params() {
    WallParams p;
    p.r_wall_m      = w_r_wall_m;
    p.half_width    = w_wall_half_width;
    p.taper         = w_wall_taper;
    p.crest_m       = w_wall_crest;
    p.wander_m      = w_wall_wander;
    p.wander_period = w_wall_wander_period;
    p.crest_noise_m = w_wall_crest_noise;
    p.crest_period  = w_wall_crest_period;
    p.face_relief_m = w_wall_face_relief;
    p.face_period   = w_wall_face_period;
    p.face_stretch  = w_wall_face_stretch;
    p.face_keep     = w_wall_face_keep;
    p.face_octaves  = w_wall_face_octaves;
    p.strata_m      = w_wall_strata_m;
    p.strata_period = w_wall_strata_period;
    p.strata_tilt   = w_wall_strata_tilt;
    p.talus_rise_m  = w_wall_talus_rise;
    p.talus_run_m   = w_wall_talus_run;
    p.talus_curve   = w_wall_talus_curve;
    p.talus_vary    = w_wall_talus_vary;
    p.seed          = w_s_wall;
    return p;
}

// The CPU's SeedWorld::mountains: the scalars; each massif is read by index
// from w_mt_a / w_mt_b (WG_MOUNTAIN_A above).
MountainParams real_mountains() {
    MountainParams m;
    m.count = w_mt_count;
    m.boss = w_mt_boss;
    m.scale = w_mt_scale;
    m.warp = w_mt_warp;
    m.spur_k = w_mt_spur_k;
    m.spur_depth = w_mt_spur_depth;
    m.crag = w_mt_crag;
    m.crag_period = w_mt_crag_period;
    m.land_margin = w_mt_land_margin;
    m.seed = w_mt_seed;
    return m;
}

// The CPU's SeedWorld::l0, rebuilt from the constants.
Layer0Params real_layer0() {
    Layer0Params p;
    p.freq = w_continent_freq;
    p.octaves = w_continent_octaves;
    p.centre_floor = w_centre_floor;
    p.centre_radius = w_centre_radius;
    p.dome_amp = w_dome_amp;
    p.edge_drop = w_edge_drop;
    p.land_offset = w_land_offset;
    p.fine_freq = w_fine_freq;
    p.fine_octaves = w_fine_octaves;
    p.fine_weight = w_fine_weight;
    p.fine_regime = w_fine_regime;
    p.regime_freq = w_regime_freq;
    p.regime_octaves = w_regime_octaves;
    p.regime_mean = w_regime_mean;
    p.regime_amp = w_regime_amp;
    p.regime_on = w_regime_on;
    p.shelf_depth = w_shelf_depth;
    p.shelf_width = w_shelf_width;
    p.shelf_regime = w_shelf_regime;
    p.land_edge = w_land_edge;
    p.inv_ring_r2 = w_inv_ring_r2;
    p.bias_centre = w_regime_bias_centre;
    p.bias_outer = w_regime_bias_outer;
    p.bias_inner_t = w_regime_bias_inner_t;
    p.bias_outer_t = w_regime_bias_outer_t;
    p.bias_rim_t = w_regime_bias_rim_t;
    p.fine_bias_centre = w_l0_fine_centre;
    p.sea_bias = w_l0_sea_bias;
    p.sea_bias_t0 = w_l0_sea_t0;
    p.seed = w_s_cont;
    p.seed_fine = w_s_fine;
    p.seed_regime = w_s_regime;
    p.mt = real_mountains();
    return p;
}

RWStructuredBuffer<float4> g_cells        : register(u11);   // xy position, z biome
RWStructuredBuffer<uint>   g_cell_off     : register(u12);
RWStructuredBuffer<uint>   g_cell_item    : register(u13);
RWStructuredBuffer<float4> g_arch         : register(u14);   // kArchRows per biome
// 2 float4 an entry. River segments first, then layer 5b's flat sites, then
// layer 11's sites. The marker in b.x says which an entry is: >= 0 a channel
// (it is the width), -1 a flat site, -2 a site's HEADER, -3 a site's
// continuation (its parameter entry and its polyline). Everything negative is
// skipped by the nearest-channel search on the sign it already tested.
RWStructuredBuffer<float4> g_rivers       : register(u15);
RWStructuredBuffer<uint>   g_river_off    : register(u16);
RWStructuredBuffer<uint>   g_river_item   : register(u17);
RWStructuredBuffer<float4> g_ent          : register(u18);   // 2 per segment
RWStructuredBuffer<uint>   g_ent_off      : register(u19);
RWStructuredBuffer<uint>   g_ent_item     : register(u20);

// Rows per biome in g_arch: three of shape, then two of surface material
// (ADR-004 L1), which only the mesher reads, then one more of shape that
// did not fit in the first three. world_gpu.cpp's kArchFloats must agree;
// --probe-field is the check that it does.
static const int kArchRows = 7;

BiomeProfile profile_of(int b) {
    BiomeProfile p;
    const float4 a0 = g_arch[b * kArchRows + 0];
    const float4 a1 = g_arch[b * kArchRows + 1];
    const float4 a2 = g_arch[b * kArchRows + 2];
    const float4 a5 = g_arch[b * kArchRows + 5];
    const float4 a6 = g_arch[b * kArchRows + 6];
    p.base_elevation = a0.x;
    p.amplitude = a0.y;
    p.octaves = (int)a0.z;
    p.lacunarity = a0.w;
    p.gain = a1.x;
    p.ridge_blend = a1.y;
    p.flatness = a1.z;
    p.overhang_strength = a1.w;
    p.cave_density = a2.x;
    p.cave_depth_min = a2.y;
    p.cave_depth_max = a2.z;
    p.detail_amp = a2.w;
    p.detail_fine_amp = a5.x;
    p.terrace_step = a5.y;
    p.terrace_riser = a5.z;
    p.terrace_fine = a5.w;
    p.strata_m = a6.x;
    return p;
}

BiomeProfile empty_profile() {
    BiomeProfile p;
    p.base_elevation = 0.0f;
    p.amplitude = 0.0f;
    p.octaves = 0;
    p.lacunarity = 2.0f;
    p.gain = 0.5f;
    p.ridge_blend = 0.0f;
    p.flatness = 1.0f;
    p.detail_amp = 0.0f;
    p.detail_fine_amp = 0.0f;
    p.terrace_step = 0.0f;
    p.terrace_riser = 1.0f;
    p.terrace_fine = 1.0f;
    p.strata_m = 0.0f;
    p.overhang_strength = 0.0f;
    p.cave_density = 0.0f;
    p.cave_depth_min = 0.0f;
    p.cave_depth_max = 0.0f;
    return p;
}

// The four nearest cells, from the bucket grid. A 5x5 neighbourhood spans
// several cell spacings at about two cells per bucket, which is why the CPU
// version only falls back to a ring search when this finds nothing.
// `out_d5` is the FIFTH nearest's distance, which the blend weight needs; see
// blend_weight in worldgen/shaders/field.h.
int cell_nearest4(float x, float z, out int4 out_idx, out float4 out_dist, out float out_d5) {
    float bd0 = 3.0e38f, bd1 = 3.0e38f, bd2 = 3.0e38f, bd3 = 3.0e38f, bd4 = 3.0e38f;
    int   bi0 = -1, bi1 = -1, bi2 = -1, bi3 = -1;

    const int B = w_cell_buckets;
    const int bx = clamp((int)((x + w_radius) / w_cell_bucket_size), 0, B - 1);
    const int bz = clamp((int)((z + w_radius) / w_cell_bucket_size), 0, B - 1);

    for (int j = bz - 2; j <= bz + 2; ++j) {
        if (j < 0 || j >= B) continue;
        for (int i = bx - 2; i <= bx + 2; ++i) {
            if (i < 0 || i >= B) continue;
            const uint bucket = (uint)(j * B + i);
            const uint o0 = g_cell_off[bucket];
            const uint o1 = g_cell_off[bucket + 1u];
            for (uint m = o0; m < o1; ++m) {
                const int ci = (int)g_cell_item[m];
                const float2 p = g_cells[ci].xy;
                const float dx = p.x - x, dz = p.y - z;
                const float d2 = dx * dx + dz * dz;
                // Insertion into a sorted four, written out rather than
                // looped: HLSL cannot index a local array dynamically without
                // spilling it to scratch, which costs more than four compares.
                if (d2 < bd0) {
                    bd4 = bd3;
                    bd3 = bd2; bi3 = bi2; bd2 = bd1; bi2 = bi1;
                    bd1 = bd0; bi1 = bi0; bd0 = d2; bi0 = ci;
                } else if (d2 < bd1) {
                    bd4 = bd3;
                    bd3 = bd2; bi3 = bi2; bd2 = bd1; bi2 = bi1;
                    bd1 = d2; bi1 = ci;
                } else if (d2 < bd2) {
                    bd4 = bd3;
                    bd3 = bd2; bi3 = bi2; bd2 = d2; bi2 = ci;
                } else if (d2 < bd3) {
                    bd4 = bd3;
                    bd3 = d2; bi3 = ci;
                } else if (d2 < bd4) {
                    bd4 = d2;
                }
            }
        }
    }

    out_idx = int4(bi0, bi1, bi2, bi3);
    out_dist = float4(sqrt(bd0), sqrt(bd1), sqrt(bd2), sqrt(bd3));
    out_d5 = bd4 < 3.0e38f ? sqrt(bd4) : 3.0e38f;
    int found = 0;
    if (bi0 >= 0) ++found;
    if (bi1 >= 0) ++found;
    if (bi2 >= 0) ++found;
    if (bi3 >= 0) ++found;
    return found;
}

// Ground height before the drainage is carved.
float real_terrain_base(float x, float z, float r, float voxel) {
    const Layer0Params l0 = real_layer0();
    const Layer0Noise l0n = layer0_noise(x, z, l0, voxel);
    const float continent = layer0_with_mountains(
        layer0_shape(l0n.n + l0.land_offset, r, l0.centre_floor, l0.centre_radius, l0.dome_amp, l0.edge_drop, l0.land_edge),
        x, z, l0.mt, voxel);
    const float shelf_w = layer0_shelf_width(l0, l0n.regime);

    // The boundary warp is what makes cell edges read as coastlines.
    const float wx = x + w_warp_amp * fbm(x * w_warp_freq, z * w_warp_freq, 2, 2.0f, 0.5f, w_s_wx);
    const float wz = z + w_warp_amp * fbm(x * w_warp_freq, z * w_warp_freq, 2, 2.0f, 0.5f, w_s_wz);

    int4 idx; float4 dist; float d5;
    const int found = cell_nearest4(wx, wz, idx, dist, d5);
    if (found == 0) return mountain_apply(layer4_height_shelf(continent, w_continent_scale, 0.0f, w_sea_level, l0.shelf_depth, shelf_w),
                                          continent, w_sea_level, x, z, l0.mt, voxel);

    // The micro-relief once; each biome scales it (world.cpp's terrain_base).
    // ... and the fine band and the roughness mask, all three through ONE
    // call site in a [loop]: inlined three times the mesher's cs_vertices
    // went over FXC's 4096 temp registers (CLAUDE.md, the inlining lesson).
    // Scalars, not an array: an array indexed by a [loop] counter is an
    // indexable temp, which this GPU puts in scratch.
    float dn = 0.0f, dnf = 0.0f, drn = 0.0f;
    const int nfields = w_rough_period > 0.0f ? 3 : 2;
    [loop] for (int fi = 0; fi < nfields; ++fi) {
        float per = w_detail_period; int oc = w_detail_octaves; float gn = w_detail_gain;
        uint sd = w_s_detail; float vx = voxel;
        if (fi == 1) { per = w_detail_fine_period; oc = w_detail_fine_octaves; sd = w_s_detail_fine; }
        if (fi == 2) { per = w_rough_period; oc = 2; gn = 0.5f; sd = rough_seed(w_s_detail_fine); vx = 0.0f; }
        const float v = layer4_detail(x, z, per, oc, gn, sd, vx);
        if (fi == 0) dn = v;
        else if (fi == 1) dnf = v;
        else drn = v;
    }
    const float rough = rough_mask(drn, w_rough_period);

    float h[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float hd[4] = {0.0f, 0.0f, 0.0f, 0.0f};   // the micro-relief, blended apart (its own coast fade)
    float wt[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const int ids[4] = {idx.x, idx.y, idx.z, idx.w};
    const float ds[4] = {dist.x, dist.y, dist.z, dist.w};
    float wall = 0.0f;

    [unroll] for (int k = 0; k < 4; ++k) {
        if (k >= found || ids[k] < 0) continue;
        // Ocean cells count toward the total weight; see blend_divisor.
        const float wk = blend_weight(ds[k], ds[0], d5, w_blend_width);
        wall += wk;
        const int b = (int)g_cells[ids[k]].z;
        if (b < 0) continue;
        if (wk <= 0.0f) continue;
        wt[k] = wk;
        // Heights are blended across the boundary, never noise parameters:
        // interpolating octave counts produces mush exactly where the player
        // is looking.
        const BiomeProfile pb = profile_of(b);
        h[k] = layer4_profile(x, z, w_biome_freq, pb, w_s_height, voxel);
        hd[k] = pb.detail_amp * dn + pb.detail_fine_amp * dnf
               * rough_scale(g_arch[b * kArchRows + 6].y, g_arch[b * kArchRows + 6].z, rough);
    }

    const float blended = layer4_blend(h[0], wt[0], h[1], wt[1], h[2], wt[2], h[3], wt[3], wall);
    const float bdetail = layer4_blend(hd[0], wt[0], hd[1], wt[1], hd[2], wt[2], hd[3], wt[3], wall)
                        * layer4_detail_fade(continent, w_sea_level, w_detail_land);
    // ADR-021 decision 4 (revised): the massifs that are not in the mask, on
    // land only (world.cpp terrain_base).
    return mountain_apply(layer4_height_shelf(continent, w_continent_scale, blended, w_sea_level, l0.shelf_depth, shelf_w) + bdetail,
                          continent, w_sea_level, x, z, l0.mt, voxel);
}

// Distance to the nearest river, with that channel's shape.
float real_nearest_river(float x, float z, out float out_w, out float out_d) {
    out_w = 0.0f;
    out_d = 0.0f;
    const int N = w_river_grid;
    if (N <= 0) return 3.0e38f;
    const int gx = clamp((int)((x + w_radius) / w_river_bin_size), 0, N - 1);
    const int gz = clamp((int)((z + w_radius) / w_river_bin_size), 0, N - 1);

    float best = 3.0e38f;
    for (int j = gz - 1; j <= gz + 1; ++j) {
        if (j < 0 || j >= N) continue;
        for (int i = gx - 1; i <= gx + 1; ++i) {
            if (i < 0 || i >= N) continue;
            const uint bin = (uint)(j * N + i);
            const uint o0 = g_river_off[bin], o1 = g_river_off[bin + 1u];
            for (uint m = o0; m < o1; ++m) {
                const uint s = g_river_item[m];
                const float4 a = g_rivers[s * 2u + 0u];
                const float4 b = g_rivers[s * 2u + 1u];
                if (b.x < 0.0f) continue;   // a flat site or a layer-11 site, not a channel
                const float d = river_segment_distance(x, z, a.x, a.y, a.z, a.w);
                if (d < best) { best = d; out_w = b.x; out_d = b.y; }
            }
        }
    }
    return best;
}

// Layer 5b over a height: the flat sites binned where the point is (in the
// river bins, width < 0). Sites never overlap, so at most one moves it.
float real_apply_flats(float h, float x, float z) {
    const int N = w_river_grid;
    if (N <= 0) return h;
    const int gx = clamp((int)((x + w_radius) / w_river_bin_size), 0, N - 1);
    const int gz = clamp((int)((z + w_radius) / w_river_bin_size), 0, N - 1);
    const uint bin = (uint)(gz * N + gx);
    const uint o0 = g_river_off[bin], o1 = g_river_off[bin + 1u];
    for (uint m = o0; m < o1; ++m) {
        const uint s = g_river_item[m];
        const float4 b = g_rivers[s * 2u + 1u];
        if (b.x >= 0.0f || b.x < -1.5f) continue;   // a channel, or a layer-11 site
        const float4 a = g_rivers[s * 2u + 0u];
        h = flat_apply(h, x, z, a.x, a.y, a.z, a.w, b.y);
    }
    return h;
}

// Layer 11 over a height (ADR-015 decision 6), the caller's side of ADR-001's
// line: which records are near a point is an index question and lives here,
// while every metre comes out of the dialect -- `site_level`, `site_bowl`,
// `site_terraces` and `site_seg_distance` are the same functions world.cpp
// calls, from worldgen/shaders/field.h.
//
// A site is a HEADER entry (marker -2) carrying its middle, footprint,
// shoulder, level, floor and stamp kind, a PARAMETER entry after it, and one
// entry per polyline segment. Only the header is in a bin. Sites never
// overlap -- the placement refuses it and a sweep guarantees it -- so at most
// one moves the ground, and the loop could stop at the first; it does not,
// because "at most one" is a property of the records and this is the half
// that would be silently wrong if it ever stopped being true.
// A site's distance from its middle -- the centre for a disc, the polyline
// for a trench -- from its header at entry s.
float real_site_distance(uint s, float x, float z) {
    const float4 a = g_rivers[s * 2u + 0u];
    const float4 q = g_rivers[(s + 1u) * 2u + 1u];
    const int nseg = (int)q.z;
    if (nseg <= 0) return sqrt((x - a.x) * (x - a.x) + (z - a.y) * (z - a.y));
    float d = 3.0e38f;
    for (int e = 0; e < nseg; ++e) {
        const float4 t = g_rivers[(s + 2u + (uint)e) * 2u + 0u];
        const float dd = site_seg_distance(x, z, t.x, t.y, t.z, t.w);
        if (dd < d) d = dd;
    }
    return d;
}

// v44, world.cpp's terrain_density exactly: how much of layer 6's overhang
// survives here (field.h site_overhang_keep), from the site whose footprint
// holds the point. The parameter entry's w says whether the site flattens
// (stamped, and the A/B not set).
//
// ADR-021 6e: the SAME walk also finds the arch whose footprint holds the
// point (arch_seg its span, arch.x its level and arch.y its rib, arch.y 0 if
// none), so a second bin walk is not inlined into every field evaluation:
// two of them took cs_vertices over FXC's 4096 temp registers (X4505).
float real_site_overhang_keep(float x, float z, out float4 arch_seg, out float2 arch) {
    arch_seg = float4(0.0f, 0.0f, 0.0f, 0.0f);
    arch = float2(0.0f, 0.0f);
    const int N = w_river_grid;
    if (N <= 0) return 1.0f;
    const int gx = clamp((int)((x + w_radius) / w_river_bin_size), 0, N - 1);
    const int gz = clamp((int)((z + w_radius) / w_river_bin_size), 0, N - 1);
    const uint bin = (uint)(gz * N + gx);
    const uint o0 = g_river_off[bin], o1 = g_river_off[bin + 1u];
    float keep = 1.0f;
    for (uint m = o0; m < o1; ++m) {
        const uint s = g_river_item[m];
        const float4 b = g_rivers[s * 2u + 1u];
        if (b.x < -0.5f && b.x > -1.5f) {
            // v45: a layer 5b flat site, its flag in b.z.
            if (b.z < 0.5f) continue;
            const float4 f = g_rivers[s * 2u + 0u];
            const float fk = site_overhang_keep(sqrt((x - f.x) * (x - f.x) + (z - f.y) * (z - f.y)), f.z, f.w);
            if (fk < keep) keep = fk;
            continue;
        }
        if (b.x > -1.5f || b.x < -2.5f) continue;   // not a site header
        const float4 q = g_rivers[(s + 1u) * 2u + 1u];
        const float4 a = g_rivers[s * 2u + 0u];
        if ((int)b.w == 6) {
            // An arch: noted when its footprint holds the point, not faded.
            if (real_site_distance(s, x, z) < a.z + a.w) {
                arch_seg = g_rivers[(s + 2u) * 2u + 0u];
                arch = float2(b.y, q.y);
            }
            continue;
        }
        if (q.w < 0.5f) continue;
        const float r = ((int)b.w == 3) ? q.y : a.z;   // a trench's half width
        const float k = site_overhang_keep(real_site_distance(s, x, z), r, a.w);
        if (k < keep) keep = k;
    }
    return keep;
}

float real_apply_sites(float h, float x, float z) {
    const int N = w_river_grid;
    if (N <= 0) return h;
    const int gx = clamp((int)((x + w_radius) / w_river_bin_size), 0, N - 1);
    const int gz = clamp((int)((z + w_radius) / w_river_bin_size), 0, N - 1);
    const uint bin = (uint)(gz * N + gx);
    const uint o0 = g_river_off[bin], o1 = g_river_off[bin + 1u];
    for (uint m = o0; m < o1; ++m) {
        const uint s = g_river_item[m];
        const float4 b = g_rivers[s * 2u + 1u];
        if (b.x > -1.5f || b.x < -2.5f) continue;   // not a site header
        const float4 a = g_rivers[s * 2u + 0u];
        const float4 p = g_rivers[(s + 1u) * 2u + 0u];
        const float4 q = g_rivers[(s + 1u) * 2u + 1u];

        // The shape: the middle for a disc, the polyline for a trench. The
        // same minimum world.cpp takes, over the same segments.
        const int nseg = (int)q.z;
        float d;
        if (nseg <= 0) {
            d = sqrt((x - a.x) * (x - a.x) + (z - a.y) * (z - a.y));
        } else {
            d = 3.0e38f;
            for (int e = 0; e < nseg; ++e) {
                const float4 t = g_rivers[(s + 2u + (uint)e) * 2u + 0u];
                const float dd = site_seg_distance(x, z, t.x, t.y, t.z, t.w);
                if (dd < d) d = dd;
            }
        }

        const float radius = a.z, shoulder = a.w;
        const float level = b.y, floor_y = b.z;
        const int   stamp = (int)b.w;
        if (stamp == 6)        { }                                                    // an arch: 3D only
        else if (stamp == 3)   h = site_level(h, d, q.y, shoulder, floor_y);          // trench
        else if (stamp == 4)   h = site_bowl(h, d, radius, shoulder, level, p.x, p.y);// bowl
        else if (stamp == 5)   h = site_terraces(h, d, radius, shoulder, level, (int)p.z, p.w);
        else if (stamp != 0)   h = site_level(h, d, radius, shoulder, floor_y);       // pad, sunken
    }
    return h;
}

// worldgen::terrain_height_nowall: everything but the ring, which the 2.5D
// height and the 3D density then apply differently. See wall_face_carve.
float real_terrain_height_nowall(float x, float z, float r, float voxel) {
    float h = real_terrain_base(x, z, r, voxel);
    float rw, rd;
    const float dist = real_nearest_river(x, z, rw, rd);
    if (dist < rw) h = river_carve(h, dist, rw, rd);
    h = real_apply_flats(h, x, z);
    h = real_apply_sites(h, x, z);
    return h;
}

float real_terrain_height(float x, float z, float r, float voxel) {
    const float h = real_terrain_height_nowall(x, z, r, voxel);
    // ADR-015 decision 3, last of all, exactly as world.cpp's terrain_height
    // applies it: after the carve, the flat sites and the sites.
    return wall_apply(h, x, z, r * w_radius, real_wall_params(), voxel);
}

// Signed distance to the nearest entrance shaft wall.
float real_nearest_entrance(float x, float y, float z) {
    const int N = w_entrance_grid;
    if (N <= 0) return 3.0e38f;
    const int gx = clamp((int)((x + w_radius) / w_entrance_bin_size), 0, N - 1);
    const int gz = clamp((int)((z + w_radius) / w_entrance_bin_size), 0, N - 1);

    float best = 3.0e38f;
    for (int j = gz - 1; j <= gz + 1; ++j) {
        if (j < 0 || j >= N) continue;
        for (int i = gx - 1; i <= gx + 1; ++i) {
            if (i < 0 || i >= N) continue;
            const uint bin = (uint)(j * N + i);
            const uint o0 = g_ent_off[bin], o1 = g_ent_off[bin + 1u];
            for (uint m = o0; m < o1; ++m) {
                const uint s = g_ent_item[m];
                const float4 a = g_ent[s * 2u + 0u];
                const float4 b = g_ent[s * 2u + 1u];
                const float sd = entrance_tube_sd(x, y, z, a.x, a.y, a.z, a.w,
                                                  b.x, b.y, b.z, b.w);
                if (sd < best) best = sd;
            }
        }
    }
    return best;
}

// Layer 6 and 7 over the blended biome parameters. Blending these is safe
// where blending octave counts would not be: they are strength multipliers on
// a shared noise field, not parameters that change what the noise looks like.
float real_terrain_density(float x, float y, float z, float voxel) {
    const float r = sqrt(x * x + z * z) / w_radius;
    // v29, exactly as world.cpp's terrain_density does it: the ring in 2.5D
    // here and its 3D FACE cut out of the finished density below.
    const float h_ground = real_terrain_height_nowall(x, z, r, voxel);
    const float h = wall_apply(h_ground, x, z, r * w_radius, real_wall_params(), voxel);

    const float wx = x + w_warp_amp * fbm(x * w_warp_freq, z * w_warp_freq, 2, 2.0f, 0.5f, w_s_wx);
    const float wz = z + w_warp_amp * fbm(x * w_warp_freq, z * w_warp_freq, 2, 2.0f, 0.5f, w_s_wz);
    int4 idx; float4 dist; float d5;
    const int found = cell_nearest4(wx, wz, idx, dist, d5);

    BiomeProfile p = empty_profile();
    const int ids[4] = {idx.x, idx.y, idx.z, idx.w};
    const float ds[4] = {dist.x, dist.y, dist.z, dist.w};
    float wsum = 0.0f, wall = 0.0f;
    [unroll] for (int k = 0; k < 4; ++k) {
        if (k >= found || ids[k] < 0) continue;
        const float wt = blend_weight(ds[k], ds[0], d5, w_blend_width);
        wall += wt;
        const int b = (int)g_cells[ids[k]].z;
        if (b < 0) continue;
        if (wt <= 0.0f) continue;
        const BiomeProfile q = profile_of(b);
        p.overhang_strength += wt * q.overhang_strength;
        p.strata_m          += wt * q.strata_m;
        p.cave_density      += wt * q.cave_density;
        p.cave_depth_min    += wt * q.cave_depth_min;
        p.cave_depth_max    += wt * q.cave_depth_max;
        wsum += wt;
    }
    const float div = blend_divisor(wsum, wall);
    if (div > 0.0f) {
        const float inv = 1.0f / div;
        p.overhang_strength *= inv;
        p.strata_m *= inv;
        p.cave_density *= inv;
        p.cave_depth_min *= inv;
        p.cave_depth_max *= inv;
    }

    // v44: no overhang over a stamped site's floor. Inside an `if`: HLSL's
    // && does not short-circuit, and the bin walk is not free.
    float4 arch_seg; float2 arch;
    const float site_keep = real_site_overhang_keep(x, z, arch_seg, arch);
    if (p.overhang_strength > 0.0f) p.overhang_strength *= site_keep;

    float d = layer6_density(x, y, z, h, p, w_overhang_freq, w_overhang_scale,
                             w_cave_freq, w_cave_carve, w_s_overhang, w_s_cave, voxel);

    // v29's face, where world.cpp's terrain_density cuts it.
    d = wall_face_carve(d, h_ground, x, y, z, r * w_radius, real_wall_params(), voxel);

    // ADR-021 6e, as world.cpp: strata, then an arch's rib over its site.
    if (p.strata_m > 0.0f)
        d = strata_carve(d, x, y, z, p.strata_m, w_strata_period, w_strata_tilt, w_s_overhang + kStrataSalt, voxel);
    if (arch.y > 0.0f)
        d = site_arch_density(d, x, y, z, arch_seg.x, arch_seg.y, arch_seg.z, arch_seg.w, arch.x, arch.y, w_s_overhang + kArchSalt, voxel);

    // Layer 7 last and outside the depth mask: the shaft is the one thing
    // allowed to reach daylight.
    const float sd = cave_wall_sd(real_nearest_entrance(x, y, z), x, y, z,
                                  w_cave_wall_amp, w_cave_wall_freq, w_s_entrance, voxel,
                                  w_entrance_falloff);
    if (sd < 0.0f) d = entrance_carve(d, sd, w_entrance_falloff, w_cave_carve);
    return d;
}

#endif  // ENGINE_REAL_FIELD_HLSL
