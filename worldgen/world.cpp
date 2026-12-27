#include "worldgen/world.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <string>
#include <cmath>
#include <functional>
#include <queue>
#include <utility>
#include <vector>

namespace worldgen {

// The shaping half of an archetype. worldgen/shaders/ does not know the table
// format, so the conversion lives on this side of the line.
static BiomeProfile profile_of(const BiomeArchetype& a) {
    BiomeProfile p;
    p.base_elevation = a.base_elevation;
    p.amplitude      = a.amplitude;
    p.octaves        = static_cast<int>(a.octaves);
    p.lacunarity     = a.lacunarity;
    p.gain           = a.gain;
    p.ridge_blend    = a.ridge_blend;
    p.flatness       = a.flatness;
    p.detail_amp     = a.detail_amp;
    p.detail_fine_amp = a.detail_fine_amp;
    p.terrace_step   = a.terrace_step;
    p.terrace_riser  = a.terrace_riser;
    p.terrace_fine   = a.terrace_fine;
    p.strata_m       = a.strata_m;
    p.overhang_strength = a.overhang_strength;
    p.cave_density      = a.cave_density;
    p.cave_depth_min    = a.cave_depth_min;
    p.cave_depth_max    = a.cave_depth_max;
    return p;
}

// --- layer 2: blue-noise scatter (Bridson) ---------------------------------
std::vector<std::pair<float, float> > scatter_cells(const WorldParams& wp, uint32_t seed) {
    // N ~= 0.683 * A / rmin^2 for Bridson, so rmin^2 ~= 0.683 * target cell area.
    const float rmin = std::sqrt(0.683f * wp.cell_area_target);
    const float R    = wp.radius;
    const float cell = rmin / 1.41421356f;
    const int   gw   = static_cast<int>(std::ceil(2.0f * R / cell)) + 1;

    std::vector<int> grid(static_cast<size_t>(gw) * gw, -1);
    std::vector<std::pair<float, float> > pts;
    std::vector<int> active;
    Rng rng(seed);

    auto gx = [&](float x) { return static_cast<int>((x + R) / cell); };
    auto gz = [&](float z) { return static_cast<int>((z + R) / cell); };

    auto fits = [&](float x, float z) {
        const int cx = gx(x), cz = gz(z);
        const int x0 = std::max(cx - 2, 0), x1 = std::min(cx + 2, gw - 1);
        const int z0 = std::max(cz - 2, 0), z1 = std::min(cz + 2, gw - 1);
        for (int j = z0; j <= z1; ++j) {
            for (int i = x0; i <= x1; ++i) {
                const int p = grid[static_cast<size_t>(j) * gw + i];
                if (p < 0) continue;
                const float dx = pts[p].first - x, dz = pts[p].second - z;
                if (dx * dx + dz * dz < rmin * rmin) return false;
            }
        }
        return true;
    };

    auto push = [&](float x, float z) {
        grid[static_cast<size_t>(gz(z)) * gw + gx(x)] = static_cast<int>(pts.size());
        active.push_back(static_cast<int>(pts.size()));
        pts.push_back(std::make_pair(x, z));
    };

    // Seed point near the centre so the home landmass always has cells.
    push(0.0f, 0.0f);

    while (!active.empty()) {
        const size_t ai = rng.next() % active.size();
        const int    pi = active[ai];
        bool placed = false;
        for (int k = 0; k < 30; ++k) {
            // A direction by rejection in the unit disc, normalised with sqrt,
            // rather than cos and sin of a random angle. Those are libm and
            // not bit-reproducible across platforms, and the cell positions
            // feed every layer below this one -- an ULP here moves a Voronoi
            // boundary, which moves a height, which moves a river.
            //
            // Rejecting straight into the annulus would have been simpler but
            // samples it uniformly by AREA where the original sampled
            // uniformly by RADIUS. The packing changes, and quota went to
            // 11.3% against a 10% tolerance. Same distribution, exact
            // arithmetic.
            float dx = 0.0f, dz = 0.0f, dd = 0.0f;
            bool  ok = false;
            for (int t = 0; t < 24 && !ok; ++t) {
                dx = rng.uniform() * 2.0f - 1.0f;
                dz = rng.uniform() * 2.0f - 1.0f;
                dd = dx * dx + dz * dz;
                ok = (dd > 1.0e-8f) && (dd <= 1.0f);
            }
            if (!ok) continue;
            const float inv = 1.0f / std::sqrt(dd);
            const float rad = rmin * (1.0f + rng.uniform());
            const float x = pts[pi].first  + dx * inv * rad;
            const float z = pts[pi].second + dz * inv * rad;
            if (x * x + z * z > R * R) continue;
            if (!fits(x, z)) continue;
            push(x, z);
            placed = true;
            break;
        }
        if (!placed) { active[ai] = active.back(); active.pop_back(); }
    }
    return pts;
}

// --- layer 4 ----------------------------------------------------------------
// Ground height in metres. Which cells are near a point is an index question,
// so the lookup and the weights live here; every metre of the result comes
// from worldgen/shaders/field.h.
float terrain_base(const SeedWorld& w, const WorldParams& wp,
                   const ArchetypeTable& table, float x, float z, float r, float voxel) {
    const Layer0Noise l0n = layer0_noise(x, z, w.l0, voxel);
    const float cont = layer0_with_mountains(layer0_shape(l0n.n + w.l0.land_offset, r, w.l0.centre_floor, w.l0.centre_radius, w.l0.dome_amp, w.l0.edge_drop, w.l0.land_edge), x, z, w.mountains, voxel);

    const float wx = x + wp.warp_amp * fbm(x * wp.warp_freq, z * wp.warp_freq, 2, 2.0f, 0.5f, w.s_wx);
    const float wz = z + wp.warp_amp * fbm(x * wp.warp_freq, z * wp.warp_freq, 2, 2.0f, 0.5f, w.s_wz);

    int   idx[4];
    float dist[4];
    float d5 = 3.4e38f;
    const int found = w.lookup.nearest4(w.pts, wx, wz, idx, dist, &d5);

    // The micro-relief once, for every biome: each scales it by its own
    // detail_amp, so blending the heights blends the amplitudes exactly.
    const float dn = layer4_detail(x, z, table.detail.period, table.detail.octaves,
                                   table.detail.gain, w.s_detail, voxel);
    // ... and the fine band under it, its own field so the two amplitudes
    // are independent of each other and of `gain`.
    const float dnf = layer4_detail(x, z, table.detail.fine_period, table.detail.fine_octaves,
                                    table.detail.gain, w.s_detail_fine, voxel);
    const float rough = layer4_roughness(x, z, wp.roughness ? table.detail.rough_period : 0.0f,
                                         w.s_detail_fine);

    float h[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float hd[4] = {0.0f, 0.0f, 0.0f, 0.0f};   // the micro-relief, blended apart (its own land fade)
    float wt[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float wall = 0.0f;
    for (int k = 0; k < found; ++k) {
        // Smoothed distance to the boundary: the gap between this cell and the
        // nearest one, which is twice the distance to the bisector -- less
        // what the fifth cell would carry, or the blend steps where the
        // fourth and fifth trade places (blend_weight in field.h). Ocean
        // cells count toward the total, which blend_divisor needs.
        const float wk = blend_weight(dist[k], dist[0], d5, wp.blend_width);
        wall = wall + wk;
        const int b = w.biome[idx[k]];
        if (b < 0) continue;
        const BiomeArchetype& a = table[b];
        h[k] = layer4_profile(x, z, wp.biome_freq, profile_of(a), w.s_height, voxel);
        hd[k] = a.detail_amp * dn + a.detail_fine_amp * rough_scale(a.rough_lo, a.rough_hi, rough) * dnf;
        wt[k] = wk;
    }

    const float blended = layer4_blend(h[0], wt[0], h[1], wt[1], h[2], wt[2], h[3], wt[3], wall);
    const float bdetail = layer4_blend(hd[0], wt[0], hd[1], wt[1], hd[2], wt[2], hd[3], wt[3], wall)
                        * layer4_detail_fade(cont, wp.sea_level, wp.detail_land ? kDetailLand : 0.0f);
    // ADR-021 decision 4 (revised): the massifs, on land only, before the
    // drainage is traced so the rivers cut gullies down them.
    return mountain_apply(layer4_height_shelf(cont, wp.continent_scale, blended, wp.sea_level,
                                              w.l0.shelf_depth, layer0_shelf_width(w.l0, l0n.regime)) + bdetail,
                          cont, wp.sea_level, x, z, w.mountains, voxel);
}

float still_water_depth(const SeedWorld& w, const WorldParams& wp, float x, float z, float r) {
    const Layer0Noise l0n = layer0_noise(x, z, w.l0, 0.0f);
    const float cont = layer0_with_mountains(layer0_shape(l0n.n + w.l0.land_offset, r, w.l0.centre_floor, w.l0.centre_radius, w.l0.dome_amp, w.l0.edge_drop, w.l0.land_edge), x, z, w.mountains, 0.0f);
    if (cont > wp.sea_level) return 0.0f;
    const float bed = layer4_height_shelf(cont, wp.continent_scale, 0.0f, wp.sea_level,
                                          w.l0.shelf_depth, layer0_shelf_width(w.l0, l0n.regime));
    return wp.sea_level * wp.continent_scale - bed;
}

int apply_param_spec(WorldParams& p, const char* spec) {
    int applied = 0;
    const std::string all = spec ? spec : "";
    size_t at = 0;
    while (at < all.size()) {
        size_t end = all.find(',', at);
        if (end == std::string::npos) end = all.size();
        const std::string kv = all.substr(at, end - at);
        at = end + 1;
        const size_t eq = kv.find('=');
        if (eq == std::string::npos) continue;
        std::string k = kv.substr(0, eq);
        while (!k.empty() && k[0] == ' ') k.erase(0, 1);
        const float v = static_cast<float>(std::atof(kv.c_str() + eq + 1));
        const float size = v > 1.0f ? v : 1.0f;
        if (k == "centre_floor") p.centre_floor = v;
        else if (k == "centre_radius") p.centre_radius = v;
        else if (k == "dome_amp") p.dome_amp = v;
        else if (k == "danger_invert") p.danger_invert = v != 0.0f;
        else if (k == "r_land") p.r_land = v;
        else if (k == "land_offset") p.land_offset = v;
        else if (k == "fine_feat") p.fine_freq = 1.0f / size;
        else if (k == "fine_weight") p.fine_weight = v;
        else if (k == "fine_regime") p.fine_regime = v;
        else if (k == "regime_feat") p.regime_freq = 1.0f / size;
        else if (k == "regime_mean") p.regime_mean = v;
        else if (k == "regime_amp") p.regime_amp = v;
        else if (k == "regime_draw") p.regime_draw = v != 0.0f;
        else if (k == "regime_size_lo") p.regime_size_lo = v;
        else if (k == "regime_size_hi") p.regime_size_hi = v;
        else if (k == "regime_mean_lo") p.regime_mean_lo = v;
        else if (k == "regime_mean_hi") p.regime_mean_hi = v;
        else if (k == "regime_amp_lo") p.regime_amp_lo = v;
        else if (k == "regime_amp_hi") p.regime_amp_hi = v;
        else if (k == "shelf_depth") p.shelf_depth = v;
        else if (k == "shelf_width") p.shelf_width = v;
        else if (k == "shelf_regime") p.shelf_regime = v;
        else if (k == "knee") p.knee = v != 0.0f;
        else if (k == "knee_k") p.knee_k = v;
        else if (k == "knee_c") p.knee_c = v;
        else if (k == "danger_w") p.danger_w = v;
        else if (k == "caves") p.placed_caves = v != 0.0f;
        else if (k == "danger_feat") p.danger_freq = 1.0f / size;
        else if (k == "danger_centre_boost") p.danger_centre_boost = v;
        else if (k == "danger_band") p.danger_band = v;
        else if (k == "danger_band_feat") p.danger_band_freq = 1.0f / size;
        else if (k == "land_cell_share") p.land_cell_share = v;
        else if (k == "sites") p.sites = v != 0.0f;
        else if (k == "wall_noise") p.wall_noise = v != 0.0f;
        else if (k == "wall_face") p.wall_face = v != 0.0f;
        else if (k == "wall_talus") p.wall_talus = v != 0.0f;
        else if (k == "site_stamp") p.site_stamp = v != 0.0f;
        else if (k == "site_flatten") p.site_flatten = v != 0.0f;
        else if (k == "roughness") p.roughness = v != 0.0f;
        else if (k == "detail_land") p.detail_land = v != 0.0f;
        else if (k == "mountains") p.mountains = v != 0.0f;
        else if (k == "radius") p.radius = v;
        else if (k == "land_radius") p.land_radius = v;
        else if (k == "regime_bias") p.regime_bias = v != 0.0f;
        else if (k == "regime_bias_centre") p.regime_bias_centre = v;
        else if (k == "regime_bias_outer") p.regime_bias_outer = v;
        else if (k == "regime_bias_inner_t") p.regime_bias_inner_t = v;
        else if (k == "regime_bias_outer_t") p.regime_bias_outer_t = v;
        else if (k == "regime_bias_land") p.regime_bias_land = v;
        else if (k == "regime_bias_rim_t") p.regime_bias_rim_t = v;
        else if (k == "regime_fine_centre") p.regime_fine_centre = v;
        else if (k == "sea_bias") p.sea_bias = v;
        else if (k == "sea_bias_t0") p.sea_bias_t0 = v;
        else continue;
        ++applied;
    }
    return applied;
}

// --- layer 0 prototype: per-seed parameters and the land knee ----------------
static float unit_draw(uint64_t world_seed, uint32_t feature) {
    return static_cast<float>(feature_seed(world_seed, feature) >> 8) * (1.0f / 16777216.0f);
}

Layer0Params make_layer0(const WorldParams& wp, uint64_t world_seed) {
    Layer0Params p = Layer0Params();   // value-initialised: mt.count and mt.boss 0 until build_world sets them
    p.freq = wp.continent_freq;
    p.octaves = wp.continent_octaves;
    p.centre_floor = wp.centre_floor;
    p.centre_radius = wp.centre_radius;
    p.dome_amp = wp.dome_amp;
    p.edge_drop = wp.edge_drop;
    p.land_offset = wp.land_offset;
    p.fine_freq = wp.fine_freq;
    p.fine_octaves = wp.fine_octaves;
    p.fine_weight = wp.fine_weight;
    p.fine_regime = wp.fine_regime;
    p.regime_freq = wp.regime_freq;
    p.regime_octaves = wp.regime_octaves;
    p.regime_mean = wp.regime_mean;
    p.regime_amp = wp.regime_amp;
    if (wp.regime_draw) {
        const float us = unit_draw(world_seed, FEATURE_REGIME_SCALE);
        const float um = unit_draw(world_seed, FEATURE_REGIME_MEAN);
        const float ua = unit_draw(world_seed, FEATURE_REGIME_AMP);
        const float size = wp.regime_size_lo + (wp.regime_size_hi - wp.regime_size_lo) * us;
        p.regime_freq = 1.0f / (size > 1.0f ? size : 1.0f);
        p.regime_mean = wp.regime_mean_lo + (wp.regime_mean_hi - wp.regime_mean_lo) * um;
        p.regime_amp = wp.regime_amp_lo + (wp.regime_amp_hi - wp.regime_amp_lo) * ua;
    }
    p.shelf_depth = wp.shelf_depth;
    p.shelf_width = wp.shelf_width;
    p.shelf_regime = wp.shelf_regime;
    // ADR-021 phase 2: the land's own edge, and the regime's radial bias.
    p.land_edge = land_edge(wp);
    // Over where the land actually ends (r_land of it), which is how the
    // danger rings are laid out: t = 0.2 is the first ring's edge before the
    // wobble moves it.
    const float ring_r = wp.r_land * wp.land_radius;
    p.inv_ring_r2 = ring_r > 0.0f ? 1.0f / (ring_r * ring_r) : 0.0f;
    p.bias_centre = wp.regime_bias ? wp.regime_bias_centre : 0.0f;
    if (wp.regime_bias) p.land_offset = wp.land_offset + wp.regime_bias_land;
    p.bias_outer  = wp.regime_bias ? wp.regime_bias_outer : 0.0f;
    // smoothstep divides by the gap between its edges: keep both apart.
    p.bias_inner_t = wp.regime_bias_inner_t > 1e-4f ? wp.regime_bias_inner_t : 1e-4f;
    p.bias_outer_t = wp.regime_bias_outer_t > p.bias_inner_t + 1e-4f ? wp.regime_bias_outer_t
                                                                    : p.bias_inner_t + 1e-4f;
    p.bias_rim_t = wp.regime_bias_rim_t < 0.9999f ? wp.regime_bias_rim_t : 0.9999f;
    // v51: the fine noise over the centre, and the seas widening outward.
    p.fine_bias_centre = wp.regime_bias ? wp.regime_fine_centre : 0.0f;
    p.sea_bias = wp.regime_bias ? wp.sea_bias : 0.0f;
    // Kept under outer_t, which is where it is full.
    const float t0_hi = p.bias_outer_t - 1e-3f;
    p.sea_bias_t0 = wp.sea_bias_t0 < t0_hi ? (wp.sea_bias_t0 > 0.0f ? wp.sea_bias_t0 : 0.0f) : t0_hi;
    // The regime is evaluated only if something reads it; off, the mask is
    // today's bit for bit.
    p.regime_on = (p.regime_mean != 0.0f || p.regime_amp != 0.0f || p.fine_regime != 0.0f ||
                   (p.shelf_width > 0.0f && p.shelf_regime != 0.0f) ||
                   p.bias_centre != 0.0f || p.bias_outer != 0.0f) ? 1 : 0;
    p.seed = feature_seed(world_seed, FEATURE_CONTINENT);
    p.seed_fine = feature_seed(world_seed, FEATURE_CONTINENT_FINE);
    p.seed_regime = feature_seed(world_seed, FEATURE_REGIME);
    return p;
}

static_assert(kMountainMax == 32, "archetypes.cpp's mountains loader bounds the count by this number");

// --- ADR-021 decision 4 (revised): the mountains -----------------------------
//
// Placed on the archipelago layer 0 makes, never on the sea: a footprint must
// be land at its (warped) edge and inland by land_margin at seven tenths of
// the way out, so the lift's fade at a coast acts only where the lift is
// already small -- which is what keeps islandness exactly as it was AND keeps
// a coarse LOD's coastline error from being multiplied by a mountain.
//
// Directions without angles: the sixteen compass points as constants, and
// axes by rejection sampling. Every roll from one generator in a fixed order,
// so the list is a pure function of the seed.
MountainParams make_mountains(const ArchetypeTable& table, const WorldParams& wp, const Layer0Params& l0,
                              uint64_t world_seed, int& candidates, int& parents) {
    MountainParams p = MountainParams();
    p.count = 0;
    candidates = 0;
    parents = 0;
    const MountainTable& mt = table.mountains;
    if (!mt.present || !wp.mountains) return p;
    p.warp = mt.warp;
    p.spur_k = mt.spur_k;
    p.spur_depth = mt.spur_depth;
    p.crag = mt.crag;
    p.crag_period = mt.crag_period_m;
    p.land_margin = mt.land_margin;
    p.seed = feature_seed(world_seed, FEATURE_MOUNTAINS);
    Rng rng(hash64(world_seed ^ static_cast<uint64_t>(FEATURE_MOUNTAINS)) ^ 0x4D4F554E54ull);

    const float R = wp.radius;
    const float ring = wp.r_land * wp.land_radius;   // the danger rings' scale
    const float sea = wp.sea_level;
    auto mask = [&](float x, float z) {
        return layer0_mask(x, z, std::sqrt(x * x + z * z) / R, l0, 0.0f);
    };
    static const float c1 = 0.92387953f, s1 = 0.38268343f, dg = 0.70710678f;
    static const float dx16[16] = {1.0f, c1, dg, s1, 0.0f, -s1, -dg, -c1, -1.0f, -c1, -dg, -s1, 0.0f, s1, dg, c1};
    static const float dz16[16] = {0.0f, s1, dg, c1, 1.0f, c1, dg, s1, 0.0f, -s1, -dg, -c1, -1.0f, -c1, -dg, -s1};

    struct Shape { float e, asym, ax, az; };
    auto draw_shape = [&](Shape& sh) {
        sh.e = mt.elong_lo + (mt.elong_hi - mt.elong_lo) * rng.uniform();
        sh.asym = mt.asym_hi * rng.uniform();
        for (int t = 0; t < 64; ++t) {
            const float ux = rng.uniform() * 2.0f - 1.0f, uz = rng.uniform() * 2.0f - 1.0f;
            const float q = ux * ux + uz * uz;
            if (q > 0.05f && q <= 1.0f) {
                const float s = 1.0f / std::sqrt(q);
                sh.ax = ux * s; sh.az = uz * s;
                return;
            }
        }
        sh.ax = 1.0f; sh.az = 0.0f;
    };
    auto reach_of = [&](float rb, const Shape& sh) {
        return rb * (1.0f + mt.warp) * std::sqrt(sh.e) * (1.0f + sh.asym);
    };
    // The edge is tested where the UNWARPED ellipse ends: the warp moves it
    // both ways, and where it pushes past a coast the lift there is already
    // nearly nothing (the profile is 0 at q = 1) and land_fac takes the rest
    // -- no coastline moves either way.
    auto fits = [&](float cx, float cz, float rb, const Shape& sh) {
        if (mask(cx, cz) <= sea + 2.0f * mt.land_margin) return false;
        const float se = std::sqrt(sh.e);
        for (int k = 0; k < 16; ++k) {
            const float along = dx16[k] * sh.ax + dz16[k] * sh.az;
            const float across = dz16[k] * sh.ax - dx16[k] * sh.az;
            const float ra = rb * se * (along > 0.0f ? 1.0f - sh.asym : 1.0f + sh.asym);
            const float rc = rb / se;
            const float inv = std::sqrt((along / ra) * (along / ra) + (across / rc) * (across / rc));
            const float edge = 1.0f / inv;
            const float x1 = cx + dx16[k] * edge, z1 = cz + dz16[k] * edge;
            if (mask(x1, z1) <= sea + 0.01f) return false;
            // Inland by land_margin out to nine tenths of the radius, where
            // the profile is down to 3% of the summit: at seven tenths it is
            // still 22%, and a coast inside that ring faded 70 m of a 330 m
            // massif's flank away over a few metres -- a sea cliff.
            const float x9 = cx + dx16[k] * edge * 0.9f, z9 = cz + dz16[k] * edge * 0.9f;
            if (mask(x9, z9) <= sea + mt.land_margin) return false;
            const float x7 = cx + dx16[k] * edge * 0.7f, z7 = cz + dz16[k] * edge * 0.7f;
            if (mask(x7, z7) <= sea + mt.land_margin) return false;
        }
        return true;
    };
    // A boss candidate is part of the MASK and may raise land out of the sea
    // round its island (decided 2026-12-17: ring 5's islands leave a natural
    // 305 m massif no room). What it may not do is change the landmass COUNT:
    // on a 50 m grid over its footprint, the land it makes connected to its
    // centre (a flood) must hold the original land of ONE island only (one
    // component of the old land inside the flood), and it may raise no
    // separate islet. Conservative: two parts of one island that join outside
    // the box read as two, and are refused. The mask is sampled once per
    // centre (`gmask`, at the widest reach tried there) and shared.
    std::vector<unsigned char> glift, gflood;
    std::vector<float> gmask;
    std::vector<int> gstack;
    const float gcell = 60.0f;
    int ghalf = 0;
    float gcx = 1.0e30f, gcz = 1.0e30f;
    auto sample_mask = [&](float cx, float cz, float reach_m) {
        const int half = static_cast<int>(reach_m / gcell) + 1;
        if (cx == gcx && cz == gcz && half <= ghalf) return;
        gcx = cx; gcz = cz; ghalf = half;
        const int n = 2 * half + 1;
        gmask.assign(size_t(n) * n, 0.0f);
        for (int j = 0; j < n; ++j)
            for (int i = 0; i < n; ++i)
                gmask[size_t(j) * n + i] = mask(cx + static_cast<float>(i - half) * gcell,
                                                cz + static_cast<float>(j - half) * gcell);
    };
    auto boss_fits = [&](float cx, float cz, float h, float rb, const Shape& sh, float reach_m, int& added) {
        if (mask(cx, cz) <= sea + 2.0f * mt.land_margin) return false;
        if (std::sqrt(cx * cx + cz * cz) + reach_m > 0.92f * R) return false;
        sample_mask(cx, cz, reach_m);
        const int half = static_cast<int>(reach_m / gcell) + 1;
        const int n = 2 * half + 1, gn = 2 * ghalf + 1, off = ghalf - half;
        glift.assign(size_t(n) * n, 0); gflood.assign(size_t(n) * n, 0);
        const uint32_t s_i = p.seed + static_cast<uint32_t>(p.count) * 0x9E3779B1u;
        auto base_at = [&](int c) { return gmask[size_t((c / n) + off) * gn + size_t((c % n) + off)] > sea; };
        for (int j = 0; j < n; ++j) {
            for (int i = 0; i < n; ++i) {
                const float x = cx + static_cast<float>(i - half) * gcell, z = cz + static_cast<float>(j - half) * gcell;
                const float m = gmask[size_t(j + off) * gn + size_t(i + off)];
                if (m <= sea - 10.0f * h / wp.continent_scale) continue;   // no lift can raise it
                const float l = mountain_one(x, z, cx, cz, h, rb, sh.ax, sh.az, sh.e, sh.asym, s_i, p, 0.0f);
                glift[size_t(j) * n + i] = m + l / wp.continent_scale > sea ? 1 : 0;
            }
        }
        // The flood of the new land from the centre.
        const int c0 = half * n + half;
        if (!glift[size_t(c0)]) return false;
        gstack.clear(); gstack.push_back(c0); gflood[size_t(c0)] = 1;
        while (!gstack.empty()) {
            const int c = gstack.back(); gstack.pop_back();
            const int i = c % n, j = c / n;
            const int nb[4] = {i > 0 ? c - 1 : -1, i < n - 1 ? c + 1 : -1, j > 0 ? c - n : -1, j < n - 1 ? c + n : -1};
            for (int q = 0; q < 4; ++q)
                if (nb[q] >= 0 && glift[size_t(nb[q])] && !gflood[size_t(nb[q])]) { gflood[size_t(nb[q])] = 1; gstack.push_back(nb[q]); }
        }
        // A new islet: land the lift made that the flood did not reach.
        for (int c = 0; c < n * n; ++c)
            if (glift[size_t(c)] && !gflood[size_t(c)] && !base_at(c)) return false;
        // The old land inside the flood: one component.
        int comps = 0;
        for (int c = 0; c < n * n; ++c) {
            if (!(gflood[size_t(c)] == 1 && base_at(c))) continue;
            if (++comps > 1) return false;
            gstack.clear(); gstack.push_back(c); gflood[size_t(c)] = 2;
            while (!gstack.empty()) {
                const int k = gstack.back(); gstack.pop_back();
                const int i = k % n, j = k / n;
                const int nb[4] = {i > 0 ? k - 1 : -1, i < n - 1 ? k + 1 : -1, j > 0 ? k - n : -1, j < n - 1 ? k + n : -1};
                for (int q = 0; q < 4; ++q)
                    if (nb[q] >= 0 && gflood[size_t(nb[q])] == 1 && base_at(nb[q])) { gflood[size_t(nb[q])] = 2; gstack.push_back(nb[q]); }
            }
        }
        // And the new land keeps `buffer` clear of any other island, so the
        // islands round it stay as apart as they were and no coarser reading
        // of the coast (layer 3's cells) joins them either.
        const int buf = 4;   // 240 m
        added = 0;
        for (int c = 0; c < n * n; ++c) {
            if (!glift[size_t(c)] || base_at(c)) continue;
            ++added;
            const int i = c % n, j = c / n;
            for (int b = -buf; b <= buf; ++b) {
                const int jj = j + b;
                if (jj < 0 || jj >= n) continue;
                for (int a = -buf; a <= buf; ++a) {
                    const int ii = i + a;
                    if (ii < 0 || ii >= n || a * a + b * b > buf * buf) continue;
                    const int k = jj * n + ii;
                    if (base_at(k) && gflood[size_t(k)] != 2) return false;
                }
            }
        }
        return true;
    };
    std::vector<float> reach;
    auto clear = [&](float cx, float cz, float rr) {
        for (int i = 0; i < p.count; ++i) {
            const float dx = cx - p.cx[i], dz = cz - p.cz[i];
            const float lim = 0.85f * (rr + reach[size_t(i)]);
            if (dx * dx + dz * dz < lim * lim) return false;
        }
        return true;
    };
    auto add = [&](float cx, float cz, float h, float rb, const Shape& sh) {
        const int i = p.count;
        p.cx[i] = cx; p.cz[i] = cz; p.h[i] = h; p.rb[i] = rb;
        p.ax[i] = sh.ax; p.az[i] = sh.az; p.e[i] = sh.e; p.asym[i] = sh.asym;
        reach.push_back(reach_of(rb, sh));
        ++p.count;
    };
    auto point = [&](float& x, float& z) {
        for (int t = 0; t < 64; ++t) {
            x = (rng.uniform() * 2.0f - 1.0f) * ring;
            z = (rng.uniform() * 2.0f - 1.0f) * ring;
            if (x * x + z * z <= ring * ring) return;
        }
        x = 0.0f; z = 0.0f;
    };
    auto radius = [&](float h, float ratio) {
        const float rb = h * ratio;
        return rb > mt.radius_min_m ? rb : mt.radius_min_m;
    };

    // 1. The boss candidates: the outermost ring's big ones. A height is
    //    drawn over [outer_min, hi]; a footprint that will not fit is tried
    //    steeper (down to two thirds of radius_lo) before the spot is given up.
    //    Of up to kOptions that fit, the one that raises the least new land
    //    out of the sea is taken: the growth is a concession, kept small.
    std::vector<std::pair<float, float> > bearings;
    for (int c = 0; c < mt.outer_count && p.count < kMountainMax; ++c) {
        struct Option { float x, z, h, rb, bx, bz; Shape sh; int added; };
        Option best = Option();
        int found = 0;
        const int kTries = 6000, kOptions = 6;
        for (int t = 0; t < kTries && found < kOptions; ++t) {
            // Uniform over the outer annulus: a direction by rejection, the
            // radius from r^2 uniform over [outer_t, 1] of ring^2.
            float bx = 1.0f, bz = 0.0f;
            for (int d = 0; d < 32; ++d) {
                const float ux = rng.uniform() * 2.0f - 1.0f, uz = rng.uniform() * 2.0f - 1.0f;
                const float q = ux * ux + uz * uz;
                if (q > 0.01f && q <= 1.0f) { const float sq = 1.0f / std::sqrt(q); bx = ux * sq; bz = uz * sq; break; }
            }
            const float r = ring * std::sqrt(mt.outer_t + (1.0f - mt.outer_t) * rng.uniform());
            const float x = bx * r, z = bz * r;
            bool apart = true;
            for (size_t k = 0; k < bearings.size() && apart; ++k)
                if (bx * bearings[k].first + bz * bearings[k].second > mt.outer_spread_cos) apart = false;
            if (!apart) continue;
            if (mask(x, z) <= sea + 2.0f * mt.land_margin) continue;
            // Taller with the tries left: the first half asks for anything up to
            // the top, the second settles towards the minimum, since a small
            // outer island can carry a 305 m peak and not a 600 m one.
            const float u = rng.uniform();
            const float top = t < kTries / 2 ? mt.height_hi_m
                                      : mt.outer_min_m + (mt.height_hi_m - mt.outer_min_m) *
                                        static_cast<float>(kTries - t) / static_cast<float>(kTries / 2);
            const float h = mt.outer_min_m + (top - mt.outer_min_m) * u * std::sqrt(u);
            // Compact: a candidate is the island's peak, and an elongated
            // footprint needs a long island.
            Shape sh;
            draw_shape(sh);
            sh.e = 1.0f + 0.35f * (sh.e - 1.0f);
            sh.asym *= 0.5f;
            // Widest first, so one sample of the mask serves all three.
            const float ratios[3] = {mt.radius_lo + (mt.radius_hi - mt.radius_lo) * rng.uniform(),
                                     mt.radius_lo, mt.radius_lo * 0.8f};
            for (int q = 0; q < 3; ++q) {
                const float rb = radius(h, ratios[q]);
                if (!clear(x, z, reach_of(rb, sh))) continue;
                int added = 0;
                if (!boss_fits(x, z, h, rb, sh, reach_of(rb, sh), added)) continue;
                if (found == 0 || added < best.added) {
                    best.x = x; best.z = z; best.h = h; best.rb = rb; best.bx = bx; best.bz = bz;
                    best.sh = sh; best.added = added;
                }
                ++found;
                break;
            }
        }
        if (found > 0) {
            add(best.x, best.z, best.h, best.rb, best.sh);
            bearings.push_back(std::make_pair(best.bx, best.bz));
            ++candidates;
        }
    }

    // 2. The rest, to `count` massifs in all: kept with a chance that grows
    //    from the centre to the rim, heights skewed small and less so outward.
    int made = p.count;
    for (int t = 0; t < 40000 && made < mt.count && p.count < kMountainMax; ++t) {
        float x = 0.0f, z = 0.0f;
        point(x, z);
        float tt = (x * x + z * z) / (ring * ring);
        if (tt > 1.0f) tt = 1.0f;
        // Cubed: linear in t kept 37% of candidates 5 km from the centre,
        // which with the centre's continental land put 4 or more massifs by
        // the start on most seeds.
        const float keep = mt.density_centre + (mt.density_rim - mt.density_centre) * tt * tt * tt;
        if (rng.uniform() >= keep) continue;
        const float d2 = x * x + z * z;
        if (d2 < mt.near_clear_m * mt.near_clear_m) continue;
        if (d2 < mt.near_within_m * mt.near_within_m) {
            int near = 0;
            for (int i = 0; i < p.count; ++i)
                if (p.cx[i] * p.cx[i] + p.cz[i] * p.cz[i] < mt.near_within_m * mt.near_within_m) ++near;
            if (near >= mt.near_max) continue;
        }
        if (mask(x, z) <= sea + 2.0f * mt.land_margin) continue;
        // u^k by repeated multiplication and one fractional step, no pow:
        // k = skew_centre .. skew_rim; lo + (hi - lo) u^k, written as u^floor(k)
        // times a linear blend to u for the fraction.
        const float k = mt.skew_centre + (mt.skew_rim - mt.skew_centre) * tt;
        const float u = rng.uniform();
        float uk = 1.0f;
        int ki = static_cast<int>(k);
        for (int m = 0; m < ki; ++m) uk *= u;
        const float frac = k - static_cast<float>(ki);
        uk = uk * (1.0f - frac + frac * u);
        const float h = mt.height_lo_m + (mt.height_hi_m - mt.height_lo_m) * uk;
        Shape sh;
        draw_shape(sh);
        const float rb = radius(h, mt.radius_lo + (mt.radius_hi - mt.radius_lo) * rng.uniform());
        if (!fits(x, z, rb, sh) || !clear(x, z, reach_of(rb, sh))) continue;
        add(x, z, h, rb, sh);
        ++made;
    }
    parents = p.count;

    // 3. Satellites: a lesser peak beside some massifs, along the parent's
    //    long axis, so the two make one ridge with two summits. Inside the
    //    parent's footprint, so only the satellite's own centre is tested.
    // Not beside a boss candidate: its land may be grown out of the sea, and a
    // satellite's land-only lift would meet that coast's fade.
    for (int i = 0; i < parents && p.count < kMountainMax; ++i) {
        if (rng.uniform() >= mt.satellite_chance) continue;
        if (i < candidates) continue;
        const float side = rng.uniform() < 0.5f ? -1.0f : 1.0f;
        const float off = (0.45f + 0.3f * rng.uniform()) * p.rb[i] * std::sqrt(p.e[i]);
        const float x = p.cx[i] + side * p.ax[i] * off, z = p.cz[i] + side * p.az[i] * off;
        if (mask(x, z) <= sea + 2.0f * mt.land_margin) continue;
        Shape sh;
        draw_shape(sh);
        sh.e = 1.0f + 0.5f * (sh.e - 1.0f);
        const float h = p.h[i] * (0.45f + 0.35f * rng.uniform());
        const float rb = p.rb[i] * (0.45f + 0.2f * rng.uniform());
        add(x, z, h, rb, sh);
    }
    return p;
}

void mountain_peaks(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                    std::vector<MountainPeak>& out) {
    out.clear();
    const MountainParams& mp = w.mountains;
    const float R = wp.radius;
    auto hat = [&](float x, float z) {
        return terrain_height(w, wp, table, x, z, std::sqrt(x * x + z * z) / R);
    };
    static const float c1 = 0.92387953f, s1 = 0.38268343f, dg = 0.70710678f;
    static const float dx16[16] = {1.0f, c1, dg, s1, 0.0f, -s1, -dg, -c1, -1.0f, -c1, -dg, -s1, 0.0f, s1, dg, c1};
    static const float dz16[16] = {0.0f, s1, dg, c1, 1.0f, c1, dg, s1, 0.0f, -s1, -dg, -c1, -1.0f, -c1, -dg, -s1};
    for (int i = 0; i < mp.count; ++i) {
        MountainPeak pk = {mp.cx[i], -1.0e9f, mp.cz[i], 0.0f};
        const float span = 0.6f * mp.rb[i];
        for (int a = -12; a <= 12; ++a) {
            for (int b = -12; b <= 12; ++b) {
                const float x = mp.cx[i] + span * static_cast<float>(a) / 12.0f;
                const float z = mp.cz[i] + span * static_cast<float>(b) / 12.0f;
                const float h = hat(x, z);
                if (h > pk.y) { pk.x = x; pk.y = h; pk.z = z; }
            }
        }
        // The foot: the lowest ground on a ring just outside the footprint.
        float base = 1.0e9f;
        const float rr = mp.rb[i] * (1.0f + mp.warp) * std::sqrt(mp.e[i]) * (1.0f + mp.asym[i]) * 1.05f;
        for (int k = 0; k < 16; ++k) {
            const float h = hat(mp.cx[i] + dx16[k] * rr, mp.cz[i] + dz16[k] * rr);
            if (h < base) base = h;
        }
        pk.base = base > wp.sea_level ? base : wp.sea_level;
        out.push_back(pk);
    }
}

// --- ADR-015 decision 3: the wall's radius, solved per seed ----------------
//
// The share of land outside radius r, read off the radial histogram
// build_world fills in the pass it already makes over the disc. No field
// evaluation here at all: the raster has computed every sample's radius and
// whether it is land, and this only adds them up.
//
// Not over land CELLS, which is where the ADR put it: a cell is about 360 m
// across, and the per-seed spread of the answer is about 600 m, so a cell
// solve would quantise away most of what solving per seed buys. The raster is
// 19.5 m.
float wall_land_outside(const float* bins, int nbins, double total, float r) {
    if (total <= 0.0 || nbins <= 0) return 0.0f;
    const float fb = r * static_cast<float>(nbins);
    int k = static_cast<int>(std::floor(fb));
    if (k < 0) k = 0;
    double out = 0.0;
    for (int i = (k < nbins ? k + 1 : nbins); i < nbins; ++i) out += bins[i];
    if (k < nbins) {
        // The part of bin k that lies outside r. Uniform within the bin:
        // the bins are 19.5 m of radius wide, so this is interpolation, not
        // a model.
        const double frac = 1.0 - static_cast<double>(fb - static_cast<float>(k));
        out += bins[k] * (frac > 0.0 ? (frac < 1.0 ? frac : 1.0) : 0.0);
    }
    return static_cast<float>(out / total);
}

// Bisection, 40 halvings of [0, 1]. Comparisons and + - * / only, which is
// what invariant 9 requires of anything that feeds the golden hash -- and
// this does, because it moves terrain.
float solve_wall_radius(const float* bins, int nbins, double total, float target) {
    if (total <= 0.0 || nbins <= 0 || target <= 0.0f || target >= 1.0f) return 0.0f;
    float lo = 0.0f, hi = 1.0f;
    for (int it = 0; it < 40; ++it) {
        const float mid = (lo + hi) * 0.5f;
        // Monotone decreasing in r, so the usual sense is reversed.
        if (wall_land_outside(bins, nbins, total, mid) > target) lo = mid;
        else hi = mid;
    }
    return (lo + hi) * 0.5f;
}

// ADR-015 decision 3: the crest, ONE height for the whole ring.
//
// It has to clear the ground on BOTH SIDES of the ring, not merely the ground
// under it, and that distinction is the whole of this function. wall_apply
// lifts terrain by the crest where the shape is 1 and leaves it alone at the
// skirt's foot, so a crest written as "the local ground plus rise" moves UP
// with a hillside the ring crosses -- and a player walking in from the low
// side climbs the face, crosses the top, and steps DOWN onto ground that was
// already higher. Measured on the first version: the crest came out 108.5 m
// BELOW the ground beside it, 2759 times over 200 seeds. Closed under the
// ring is not closed.
//
// One height for the ring fixes it by construction and costs nothing on the
// GPU: a float in the constants rather than a profile buffer, a root
// parameter and a way to index it by angle -- which would need atan, which
// invariant 9 forbids upstream of the hash.
//
// It also reads better than the alternative. A ring that follows the hills
// is a mountain range; a ring at one height is a wall somebody built, which
// is what it is.
void solve_wall_crest(SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table) {
    w.wall_crest_m = 0.0f;
    w.wall_ground_max = 0.0f;
    if (!table.wall.present || w.r_wall_m <= 0.0f) return;
    // Round the ring without trigonometry: march a unit vector by its own
    // tangent step and renormalise with sqrt, which is what the cave tunnels
    // already do for the same reason (invariant 9).
    const int   N = 2048;
    const float dth = 2.0f * 3.14159265f / static_cast<float>(N);
    const float reach = 0.5f * table.wall.width_m;
    float ux = 1.0f, uz = 0.0f;
    float ground_max = -1.0e9f;
    for (int k = 0; k < N; ++k) {
        const float nx = ux - uz * dth, nz = uz + ux * dth;
        const float inv = 1.0f / std::sqrt(nx * nx + nz * nz);
        ux = nx * inv; uz = nz * inv;
        // The band across the ring, and a margin either side: the crest has
        // to beat what a player can stand on next to it, not only what is
        // under the middle of it.
        //
        // Centred on the WANDERED radius since v27, not the nominal one. The
        // old march happened to span the wander as well, because o = -3..3
        // reaches +-225 m where the band is +-150 -- but only by luck of two
        // numbers that are both data, and a bigger wander or a narrower band
        // would have left the crest solved against ground the ring no longer
        // crosses. Asking where the ring IS costs one fbm per bearing.
        const float rw_b = wall_ring_radius(ux * w.r_wall_m, uz * w.r_wall_m,
                                            w.r_wall_m, wall_params(w, table));
        for (int o = -3; o <= 3; ++o) {
            const float rm = rw_b + static_cast<float>(o) * (reach / 2.0f);
            const float x = ux * rm, z = uz * rm;
            const float rr = std::sqrt(x * x + z * z) / wp.radius;
            const float g = terrain_height(w, wp, table, x, z, rr);   // the wall is still off
            if (g > ground_max) ground_max = g;
        }
    }
    w.wall_ground_max = ground_max;
    const float want = ground_max + table.wall.rise_m;
    w.wall_crest_m = want > table.wall.abs_m ? want : table.wall.abs_m;
}

void apply_land_knee(Layer0Params& l0, const WorldParams& wp,
                     float& raw_land, float& knee_land, float& ms) {
    const std::chrono::high_resolution_clock::time_point t0 = std::chrono::high_resolution_clock::now();
    // The noise once per sample; the offset only enters layer0_shape, so each
    // pass of the bisection is the radial shape and a comparison.
    const int   G = wp.knee_grid > 8 ? wp.knee_grid : 8;
    const float R = wp.radius;
    const float step = 2.0f * R / G;
    std::vector<float> nn, rr;
    nn.reserve(static_cast<size_t>(G) * G);
    rr.reserve(static_cast<size_t>(G) * G);
    for (int j = 0; j < G; ++j) {
        const float z = -R + (j + 0.5f) * step;
        for (int i = 0; i < G; ++i) {
            const float x = -R + (i + 0.5f) * step;
            const float r = std::sqrt(x * x + z * z) / R;
            if (r > l0.land_edge) continue;   // the land's disc, as land_fraction counts it
            nn.push_back(layer0_noise(x, z, l0, 0.0f).n);
            rr.push_back(r);
        }
    }
    const long long disc = static_cast<long long>(nn.size());
    auto land_at = [&](float off) {
        long long land = 0;
        for (size_t k = 0; k < nn.size(); ++k) {
            if (layer0_shape(nn[k] + off, rr[k], l0.centre_floor, l0.centre_radius, l0.dome_amp, l0.edge_drop, l0.land_edge) > wp.sea_level) ++land;
        }
        return land;
    };
    const long long raw = land_at(l0.land_offset);
    raw_land = disc > 0 ? static_cast<float>(static_cast<double>(raw) / disc) : 0.0f;
    knee_land = raw_land;
    const float k = wp.knee_k, c = wp.knee_c;
    if (disc > 0 && raw_land > k && c > k) {
        const float e = raw_land - k;
        const float target = k + (c - k) * e / (e + (c - k));
        const long long want = static_cast<long long>(target * static_cast<float>(disc) + 0.5f);
        // Land is monotone in the offset (smax is), so bisect: hi keeps
        // land >= want, lo has less. 16 passes is 1e-5 of mask.
        float hi = l0.land_offset, lo = l0.land_offset - 0.6f;
        for (int it = 0; it < 16; ++it) {
            const float mid = 0.5f * (lo + hi);
            if (land_at(mid) >= want) hi = mid; else lo = mid;
        }
        l0.land_offset = hi;
        knee_land = static_cast<float>(static_cast<double>(land_at(hi)) / disc);
    }
    const std::chrono::high_resolution_clock::time_point t1 = std::chrono::high_resolution_clock::now();
    ms = static_cast<float>(std::chrono::duration<double, std::milli>(t1 - t0).count());
}

// Distance to the nearest river segment, with that channel's shape. Shared by
// the carve and the relief renderer, so the water is drawn where it is.
float nearest_river(const SeedWorld& w, const WorldParams& wp,
                           float x, float z, float& out_w, float& out_d) {
    out_w = 0.0f;
    out_d = 0.0f;
    if (w.rivers.empty()) return 3.4e38f;

    const float R = wp.radius;
    const int   gx = std::min(w.rgrid_n - 1, std::max(0, static_cast<int>((x + R) / w.rgrid_cell)));
    const int   gz = std::min(w.rgrid_n - 1, std::max(0, static_cast<int>((z + R) / w.rgrid_cell)));

    float best_d = 3.4e38f;
    float best_w = 0.0f, best_depth = 0.0f;
    for (int j = gz - 1; j <= gz + 1; ++j) {
        if (j < 0 || j >= w.rgrid_n) continue;
        for (int i = gx - 1; i <= gx + 1; ++i) {
            if (i < 0 || i >= w.rgrid_n) continue;
            const std::vector<int>& bin = w.rgrid[static_cast<size_t>(j) * w.rgrid_n + i];
            for (size_t m = 0; m < bin.size(); ++m) {
                const SeedWorld::RiverSeg& s = w.rivers[bin[m]];
                const float d = river_segment_distance(x, z, s.ax, s.az, s.bx, s.bz);
                if (d < best_d) { best_d = d; best_w = s.width; best_depth = s.depth; }
            }
        }
    }
    out_w = best_w;
    out_d = best_depth;
    return best_d;
}

// Ground height with the drainage carved in. The tracing in build_rivers runs
// against terrain_base, so this is the one place the two must not be confused:
// carving the surface the rivers were traced on would feed back on itself.
// Everything that makes the ground EXCEPT the ring, which the 2.5D height and
// the 3D density then apply differently: see wall_face_carve. Split so that
// both read the same pre-wall ground -- recovering it from the walled height
// means dividing by (1 - shape), which is singular on the ring's flat top.
float terrain_height_nowall(const SeedWorld& w, const WorldParams& wp,
                            const ArchetypeTable& table, float x, float z, float r, float voxel) {
    float h = terrain_base(w, wp, table, x, z, r, voxel);
    float rw = 0.0f, rd = 0.0f;
    const float dist = nearest_river(w, wp, x, z, rw, rd);
    if (dist < rw) h = river_carve(h, dist, rw, rd);
    // Layer 5b after the carve. A site keeps clear of every channel, so the
    // order only matters to say which wins: the site.
    const int fs = flat_site_at(w, x, z, 0.0f);
    if (fs >= 0) {
        const SeedWorld::FlatSite& f = w.flats[static_cast<size_t>(fs)];
        h = flat_apply(h, x, z, f.x, f.z, f.radius, f.shoulder, f.level);
    }
    // ADR-015 decision 6, layer 11: the sites, after the flat sites and for
    // the same reason -- a site keeps clear of every flat site, so the order
    // only says which would win, and it is the site. Sites never overlap
    // each other (spacing_m is measured between footprints), so at most one
    // stamp applies at a point.
    if (wp.site_stamp) {
        const int st = site_at(w, table, x, z, 0.0f);
        if (st >= 0) h = site_apply(w, table, x, z, h, st);
    }
    // ADR-015 decision 3, last of all: the ring. After the river carve for
    // the reason the carve comes after the base -- layer 5 traces its
    // drainage on the finished heightfield, and a wall inside that
    // heightfield turns the whole interior into one filled basin at crest
    // height. Traced first and walled after, the ring dams what it crosses
    // and layer 5 keeps "descends and reaches the sea" by construction.
    // After the flat sites too, so a pad cannot cut a notch through it.
    return h;
}

float terrain_height(const SeedWorld& w, const WorldParams& wp,
                     const ArchetypeTable& table, float x, float z, float r, float voxel) {
    const float h = terrain_height_nowall(w, wp, table, x, z, r, voxel);
    if (w.wall_crest_m <= 0.0f) return h;
    return wall_apply(h, x, z, r * wp.radius, wall_params(w, table), voxel);
}

WallParams wall_params(const SeedWorld& w, const ArchetypeTable& table) {
    WallParams p;
    p.r_wall_m      = w.r_wall_m;
    p.half_width    = 0.5f * table.wall.width_m;
    p.taper         = table.wall.taper;
    p.crest_m       = w.wall_crest_m;
    p.wander_m      = w.wall_noise_on ? table.wall.wander_m : 0.0f;
    p.wander_period = table.wall.wander_period_m;
    p.crest_noise_m = w.wall_noise_on ? table.wall.crest_noise_m : 0.0f;
    p.crest_period  = table.wall.crest_period_m;
    // v29's face. Read by wall_face_carve alone, so switching it off cannot
    // move terrain_height and cannot move the golden hash.
    p.face_relief_m = w.wall_face_on ? table.wall.face_relief_m : 0.0f;
    p.face_period   = table.wall.face_period_m;
    p.face_stretch  = table.wall.face_stretch;
    p.face_keep     = table.wall.face_keep;
    p.face_octaves  = table.wall.face_octaves;
    p.strata_m      = w.wall_face_on ? table.wall.strata_m : 0.0f;
    p.strata_period = table.wall.strata_period_m;
    p.strata_tilt   = table.wall.strata_tilt;
    // v30's apron. Unlike the face this IS in terrain_height, so switching it
    // off moves the golden hash -- which is what makes --no-talus a real A/B
    // of the world rather than of the picture.
    p.talus_rise_m  = w.wall_talus_on ? table.wall.talus_rise_m : 0.0f;
    p.talus_run_m   = table.wall.talus_run_m;
    p.talus_curve   = table.wall.talus_curve;
    p.talus_vary    = w.wall_face_on ? table.wall.talus_vary : 0.0f;
    p.seed          = w.s_wall;
    return p;
}

bool wall_near(const SeedWorld& w, const ArchetypeTable& table, float x, float z, float margin) {
    if (w.r_wall_m <= 0.0f || !table.wall.present) return false;
    const float r_m = std::sqrt(x * x + z * z);
    // The WANDERED radius, or every exclusion this gates -- trees, rocks,
    // forage, the flat sites, layer 11's sites, the spawn's ground test --
    // would be a circle while the face is not, and the ring would grow trees
    // wherever it bulged out from under its own clearance.
    const float rw = wall_ring_radius(x, z, r_m, wall_params(w, table));
    const float d = r_m > rw ? r_m - rw : rw - r_m;
    return d < wall_clearance(w, table) + margin;
}

// How far from the ring's centre line its ground is ITS OWN, and since v30
// that is the half width PLUS the apron's longest reach. Everything the ring
// excludes -- trees, rocks, forage, the flat sites, layer 11's sites, the
// spawn's ground test -- has to keep off the talus too, or a wood grows on
// the rubble pile. One function, so the geometry and the exclusion cannot
// drift apart, which is the lesson wall_ring_radius was factored out for.
float wall_clearance(const SeedWorld& w, const ArchetypeTable& table) {
    float c = 0.5f * table.wall.width_m;
    // THE LARGEST THE MODULATION CAN MAKE THE CONE, and that is a
    // correctness bound rather than a taste. wall_apply runs AFTER the site
    // stamps and the flat sites, so anything stamped under the apron has the
    // apron added on top of it: at half this width a site pad that had been
    // level to 0.000 m came out 2.938 m out of level, and a sliver of new
    // dry land appeared outside every biome cell's reach. The apron is the
    // last thing the heightfield does, so the ground it can reach is the
    // ground nothing else may claim.
    if (w.wall_talus_on && table.wall.talus_rise_m > 0.0f)
        c = c + table.wall.talus_run_m * (1.0f + table.wall.talus_vary);
    return c;
}

bool cave_mouth_near(const SeedWorld& w, float x, float z, float margin) {
    for (size_t m = 0; m < w.caves.size(); ++m) {
        const SeedWorld::Cave& c = w.caves[m];
        if (c.sealed) continue;
        const float r = w.entrances[static_cast<size_t>(c.seg_begin)].ra * 1.6f + margin;
        const float dx = x - c.x, dz = z - c.z;
        if (dx * dx + dz * dz < r * r) return true;
    }
    return false;
}

int flat_site_at(const SeedWorld& w, float x, float z, float margin) {
    if (w.flats.empty() || w.fgrid.empty()) return -1;
    // The disc's radius from the river grid's own geometry, as build_flats
    // binned with: the same arithmetic both sides, so a point finds its bin.
    const float R = 0.5f * w.rgrid_cell * static_cast<float>(w.rgrid_n);
    const int   gx = std::min(w.rgrid_n - 1, std::max(0, static_cast<int>((x + R) / w.rgrid_cell)));
    const int   gz = std::min(w.rgrid_n - 1, std::max(0, static_cast<int>((z + R) / w.rgrid_cell)));
    const std::vector<int>& bin = w.fgrid[static_cast<size_t>(gz) * w.rgrid_n + gx];
    for (size_t m = 0; m < bin.size(); ++m) {
        const SeedWorld::FlatSite& f = w.flats[static_cast<size_t>(bin[m])];
        const float dx = x - f.x, dz = z - f.z;
        const float o = f.radius + f.shoulder + margin;
        if (dx * dx + dz * dz < o * o) return bin[m];
    }
    return -1;
}

// --- layer 11: sites (ADR-015 decision 6) -----------------------------------

namespace {

}  // namespace

// The shoulder a kind's stamp eases back across: a share of the footprint,
// never under shoulder_min_m. ONE expression, read by the stamp, the claim,
// the placement and the GPU upload, so the four cannot disagree about how
// wide a site is -- which is exactly the drift that would show up as the
// mesher and the CPU meshing different ground.
float site_shoulder(const SiteKind& k) {
    const float sh = k.radius_m * k.shoulder;
    return sh > k.shoulder_min_m ? sh : k.shoulder_min_m;
}

namespace {

// Metres from (x, z) to a site's SHAPE: its middle for a disc, its polyline
// for a trench. Which segments are near a sample is an index question and
// stays here, outside the dialect, exactly as it does for the rivers.
inline float site_shape_distance(const SeedWorld& w, const SeedWorld::Site& s,
                                 float x, float z) {
    if (s.seg_count <= 0) {
        const float dx = x - s.x, dz = z - s.z;
        return std::sqrt(dx * dx + dz * dz);
    }
    float best = 3.4e38f;
    for (int m = 0; m < s.seg_count; ++m) {
        const SeedWorld::SiteSeg& g = w.site_segs[static_cast<size_t>(s.seg_begin + m)];
        const float d = site_seg_distance(x, z, g.ax, g.az, g.bx, g.bz);
        if (d < best) best = d;
    }
    return best;
}

// The EXACT distance between two site SHAPES -- point to point, point to
// polyline, polyline to polyline. One predicate with three callers: the take
// loop that refuses a clash, the sweep that guarantees none survived, and
// validate, which asserts it. Sampling endpoints instead was wrong in a way
// that only showed up as one pair in sixty seeds, and worse, it made the
// guard and the rule agree BY SHARING A MISTAKE -- validate counted zero
// because it was asking the same approximate question the placement asked.
//
// Segment to segment is the clamped parametric minimum: + - * / and sqrt,
// which is all this side of the hash may use anyway.
inline float seg_seg_distance(float ax, float az, float bx, float bz,
                              float cx, float cz, float dx2, float dz2) {
    const float ux = bx - ax, uz = bz - az;
    const float vx = dx2 - cx, vz = dz2 - cz;
    const float wx = ax - cx, wz = az - cz;
    const float a = ux * ux + uz * uz;
    const float b = ux * vx + uz * vz;
    const float c = vx * vx + vz * vz;
    const float d = ux * wx + uz * wz;
    const float e = vx * wx + vz * wz;
    const float den = a * c - b * b;
    float sN, tN;
    if (den > 1.0e-6f) {
        sN = (b * e - c * d) / den;
        if (sN < 0.0f) sN = 0.0f;
        if (sN > 1.0f) sN = 1.0f;
    } else {
        sN = 0.0f;   // parallel: any s will do, the clamps below find the end
    }
    tN = (c > 0.0f) ? (b * sN + e) / c : 0.0f;
    if (tN < 0.0f) { tN = 0.0f; sN = (a > 0.0f) ? -d / a : 0.0f; }
    else if (tN > 1.0f) { tN = 1.0f; sN = (a > 0.0f) ? (b - d) / a : 0.0f; }
    if (sN < 0.0f) sN = 0.0f;
    if (sN > 1.0f) sN = 1.0f;
    const float px = ax + ux * sN - (cx + vx * tN);
    const float pz = az + uz * sN - (cz + vz * tN);
    return std::sqrt(px * px + pz * pz);
}

// Either shape as (middle, run of segments). A disc passes count 0.
inline float shape_gap(const SeedWorld::SiteSeg* sa, int na, float ax, float az,
                       const SeedWorld::SiteSeg* sb, int nb, float bx, float bz) {
    if (na <= 0 && nb <= 0) {
        const float dx = ax - bx, dz = az - bz;
        return std::sqrt(dx * dx + dz * dz);
    }
    float best = 3.4e38f;
    if (na <= 0) {
        for (int m = 0; m < nb; ++m) {
            const float d = site_seg_distance(ax, az, sb[m].ax, sb[m].az, sb[m].bx, sb[m].bz);
            if (d < best) best = d;
        }
        return best;
    }
    if (nb <= 0) {
        for (int m = 0; m < na; ++m) {
            const float d = site_seg_distance(bx, bz, sa[m].ax, sa[m].az, sa[m].bx, sa[m].bz);
            if (d < best) best = d;
        }
        return best;
    }
    for (int m = 0; m < na; ++m)
        for (int q = 0; q < nb; ++q) {
            const float d = seg_seg_distance(sa[m].ax, sa[m].az, sa[m].bx, sa[m].bz,
                                             sb[q].ax, sb[q].az, sb[q].bx, sb[q].bz);
            if (d < best) best = d;
        }
    return best;
}

}  // namespace

// The exact gap between two placed sites, for validate: a guard that asks a
// different question from the rule is a guard that agrees by accident.
float site_gap(const SeedWorld& w, const SeedWorld::Site& a, const SeedWorld::Site& b) {
    return shape_gap(a.seg_count > 0 ? &w.site_segs[static_cast<size_t>(a.seg_begin)] : nullptr,
                     a.seg_count, a.x, a.z,
                     b.seg_count > 0 ? &w.site_segs[static_cast<size_t>(b.seg_begin)] : nullptr,
                     b.seg_count, b.x, b.z);
}

// The claim is the FOOTPRINT plus the shoulder: radius_m round the middle, or
// round the polyline. A trench's channel (half_width_m) is narrower than its
// footprint by construction (the loader checks it), so the claim covers the
// banks and not just the water.
float site_distance_at(const SeedWorld& w, const ArchetypeTable& table,
                       float x, float z, int kind, float want) {
    if (w.sites.empty() || w.sgrid.empty()) return 3.4e38f;
    const float R = 0.5f * w.rgrid_cell * static_cast<float>(w.rgrid_n);
    const int   gx = std::min(w.rgrid_n - 1, std::max(0, static_cast<int>((x + R) / w.rgrid_cell)));
    const int   gz = std::min(w.rgrid_n - 1, std::max(0, static_cast<int>((z + R) / w.rgrid_cell)));
    const std::vector<int>& bin = w.sgrid[static_cast<size_t>(gz) * w.rgrid_n + gx];
    float best = 3.4e38f;
    for (size_t m = 0; m < bin.size(); ++m) {
        const SeedWorld::Site& s = w.sites[static_cast<size_t>(bin[m])];
        if (kind >= 0 && s.kind != kind) continue;
        const SiteKind& k = table.sites.kinds[static_cast<size_t>(s.kind)];
        const float d = site_shape_distance(w, s, x, z) - (k.radius_m + site_shoulder(k));
        if (d < best) { best = d; if (best < want) return best; }
    }
    return best;
}

int site_at(const SeedWorld& w, const ArchetypeTable& table, float x, float z,
            float margin, int kind) {
    if (w.sites.empty() || w.sgrid.empty()) return -1;
    const float R = 0.5f * w.rgrid_cell * static_cast<float>(w.rgrid_n);
    const int   gx = std::min(w.rgrid_n - 1, std::max(0, static_cast<int>((x + R) / w.rgrid_cell)));
    const int   gz = std::min(w.rgrid_n - 1, std::max(0, static_cast<int>((z + R) / w.rgrid_cell)));
    const std::vector<int>& bin = w.sgrid[static_cast<size_t>(gz) * w.rgrid_n + gx];
    for (size_t m = 0; m < bin.size(); ++m) {
        const SeedWorld::Site& s = w.sites[static_cast<size_t>(bin[m])];
        if (kind >= 0 && s.kind != kind) continue;
        const SiteKind& k = table.sites.kinds[static_cast<size_t>(s.kind)];
        if (site_shape_distance(w, s, x, z) < k.radius_m + site_shoulder(k) + margin)
            return bin[m];
    }
    return -1;
}

// THE ONE "THIS GROUND IS CLAIMED" QUESTION. See world.h for why it is a
// distance and not a bool, and for what `want` and `ignore_site_kind` mean.
//
// Cheapest claimant first, so the early-out pays: the ring is three
// operations, the flat sites and the sites are one bin lookup each, and the
// cave mouths are a walk of every cave in the world.
float claimed_distance(const SeedWorld& w, const ArchetypeTable& table,
                       float x, float z, float want, int ignore_site_kind,
                       bool ignore_wall) {
    float best = 3.4e38f;
    if (w.r_wall_m > 0.0f && table.wall.present && !ignore_wall) {
        // THE WANDERED RADIUS, as wall_near has used since v27 and this has
        // not. The two disagreed by the wander, up to 60 m, which was a
        // standing gap: the predicate nine callers actually go through was a
        // CIRCLE while the ring is not one, so it claimed ground the ring had
        // wandered away from and left ground the ring had wandered onto.
        //
        // v30 is what forced it. The apron widens this claim by its own run,
        // and widening a claim that is already up to 60 m off in both
        // directions cost the sites layer real candidate ground -- a kind
        // placing 3 or 4 sites out of ten surviving candidates came up short
        // on 3 seeds in 200. Measured exactly, the claim is tighter than the
        // circle was even with the apron inside it.
        //
        // THE CHEAP CIRCLE IS STILL THE REJECT, which is what makes an fbm
        // affordable on the world's commonest test: outside the nominal band
        // widened by the wander the ring cannot be the claimant at all, and
        // that is a subtract and a compare, exactly as wall_apply does it.
        const float r_m = std::sqrt(x * x + z * z);
        const float clear = wall_clearance(w, table);
        const float d0 = r_m > w.r_wall_m ? r_m - w.r_wall_m : w.r_wall_m - r_m;
        if (d0 < clear + table.wall.wander_m) {
            const float rw = wall_ring_radius(x, z, r_m, wall_params(w, table));
            const float d = (r_m > rw ? r_m - rw : rw - r_m) - clear;
            if (d < best) best = d;
            if (best < want) return best;
        }
    }
    if (!w.flats.empty() && !w.fgrid.empty()) {
        const float R = 0.5f * w.rgrid_cell * static_cast<float>(w.rgrid_n);
        const int   gx = std::min(w.rgrid_n - 1, std::max(0, static_cast<int>((x + R) / w.rgrid_cell)));
        const int   gz = std::min(w.rgrid_n - 1, std::max(0, static_cast<int>((z + R) / w.rgrid_cell)));
        const std::vector<int>& bin = w.fgrid[static_cast<size_t>(gz) * w.rgrid_n + gx];
        for (size_t m = 0; m < bin.size(); ++m) {
            const SeedWorld::FlatSite& f = w.flats[static_cast<size_t>(bin[m])];
            const float dx = x - f.x, dz = z - f.z;
            const float d = std::sqrt(dx * dx + dz * dz) - (f.radius + f.shoulder);
            if (d < best) best = d;
        }
        if (best < want) return best;
    }
    if (!w.sites.empty() && !w.sgrid.empty()) {
        // A rock kind BOUND to a site is that site's own furniture: it must
        // not be excluded by the claim of the very site it belongs to, or
        // the three stone kinds would produce nothing at all with every
        // check still green. Exempt from THAT kind and from no other.
        const float d = site_distance_at(w, table, x, z, -1, want);
        if (ignore_site_kind < 0 || d >= want) {
            if (d < best) best = d;
        } else {
            // One kind exempt: ask again, skipping it, which costs a second
            // bin walk only where the exempt kind is actually near.
            float keep = 3.4e38f;
            const float R = 0.5f * w.rgrid_cell * static_cast<float>(w.rgrid_n);
            const int   gx = std::min(w.rgrid_n - 1, std::max(0, static_cast<int>((x + R) / w.rgrid_cell)));
            const int   gz = std::min(w.rgrid_n - 1, std::max(0, static_cast<int>((z + R) / w.rgrid_cell)));
            const std::vector<int>& bin = w.sgrid[static_cast<size_t>(gz) * w.rgrid_n + gx];
            for (size_t m = 0; m < bin.size(); ++m) {
                const SeedWorld::Site& sx = w.sites[static_cast<size_t>(bin[m])];
                if (sx.kind == ignore_site_kind) continue;
                const SiteKind& k = table.sites.kinds[static_cast<size_t>(sx.kind)];
                const float dd = site_shape_distance(w, sx, x, z) - (k.radius_m + site_shoulder(k));
                if (dd < keep) keep = dd;
            }
            if (keep < best) best = keep;
        }
        if (best < want) return best;
    }
    for (size_t m = 0; m < w.caves.size(); ++m) {
        const SeedWorld::Cave& c = w.caves[m];
        if (c.sealed) continue;
        const float r = w.entrances[static_cast<size_t>(c.seg_begin)].ra * 1.6f;
        const float dx = x - c.x, dz = z - c.z;
        const float d = std::sqrt(dx * dx + dz * dz) - r;
        if (d < best) { best = d; if (best < want) return best; }
    }
    return best;
}

// What a site does to the ground at (x, z). Three of the five stamp kinds
// come out of one function in the dialect; see field.h.
float site_apply(const SeedWorld& w, const ArchetypeTable& table,
                 float x, float z, float h, int si) {
    const SeedWorld::Site& s = w.sites[static_cast<size_t>(si)];
    const SiteKind& k = table.sites.kinds[static_cast<size_t>(s.kind)];
    if (k.stamp == SITE_STAMP_NONE || k.stamp == SITE_STAMP_ARCH) return h;   // an arch is 3D only
    const float d  = site_shape_distance(w, s, x, z);
    const float sh = site_shoulder(k);
    if (k.stamp == SITE_STAMP_TRENCH)
        return site_level(h, d, k.half_width_m, sh, s.floor_y);
    if (k.stamp == SITE_STAMP_BOWL)
        return site_bowl(h, d, k.radius_m, sh, s.level, k.depth_m, k.rim_m);
    if (k.stamp == SITE_STAMP_TERRACES)
        return site_terraces(h, d, k.radius_m, sh, s.level, k.steps, k.rise_m);
    return site_level(h, d, k.radius_m, sh, s.floor_y);   // pad and sunken_floor
}

// Layer 6. The per-biome cave and overhang parameters are blended across the
// nearest cells, the same weights layer 4 uses for heights.
//
// Blending these is safe where blending octave counts would not be: they are
// strength multipliers on a shared noise field, not parameters that change
// what the noise looks like. A biome boundary with a step in cave density
// would read as tunnels stopping dead at an invisible line.
// In two halves: what one column (x, z) shares at every height, and the 3D layers
// at a height. A caller that walks a column asks for the first half once.
DensityColumn density_column(const SeedWorld& w, const WorldParams& wp,
                             const ArchetypeTable& table, float x, float z, float voxel) {
    const float r = std::sqrt(x * x + z * z) / wp.radius;
    // The ring in 2.5D, exactly as terrain_height has it. Its 3D FACE is cut
    // out of the finished DENSITY further down (wall_face_carve), because a
    // cut in the HEIGHT folds the field: see that function's comment.
    const float h_ground = terrain_height_nowall(w, wp, table, x, z, r, voxel);
    float h = h_ground;
    if (w.wall_crest_m > 0.0f) {
        h = wall_apply(h, x, z, r * wp.radius, wall_params(w, table), voxel);
    }

    const float wx = x + wp.warp_amp * fbm(x * wp.warp_freq, z * wp.warp_freq, 2, 2.0f, 0.5f, w.s_wx);
    const float wz = z + wp.warp_amp * fbm(x * wp.warp_freq, z * wp.warp_freq, 2, 2.0f, 0.5f, w.s_wz);
    int   idx[4];
    float dist[4];
    float d5 = 3.4e38f;
    const int found = w.lookup.nearest4(w.pts, wx, wz, idx, dist, &d5);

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

    float wsum = 0.0f, wall = 0.0f;
    for (int k = 0; k < found; ++k) {
        const float wt = blend_weight(dist[k], dist[0], d5, wp.blend_width);
        wall = wall + wt;
        const int b = w.biome[idx[k]];
        if (b < 0) continue;
        if (wt <= 0.0f) continue;
        const BiomeArchetype& a = table[b];
        p.overhang_strength = p.overhang_strength + wt * a.overhang_strength;
        p.strata_m          = p.strata_m          + wt * a.strata_m;
        p.cave_density      = p.cave_density      + wt * a.cave_density;
        p.cave_depth_min    = p.cave_depth_min    + wt * a.cave_depth_min;
        p.cave_depth_max    = p.cave_depth_max    + wt * a.cave_depth_max;
        wsum = wsum + wt;
    }
    const float div = blend_divisor(wsum, wall);
    if (div > 0.0f) {
        const float inv = 1.0f / div;
        p.overhang_strength = p.overhang_strength * inv;
        p.strata_m          = p.strata_m * inv;
        p.cave_density      = p.cave_density * inv;
        p.cave_depth_min    = p.cave_depth_min * inv;
        p.cave_depth_max    = p.cave_depth_max * inv;
    }

    // v44: no overhang over a stamped site's floor (field.h site_overhang_keep).
    // Sites never overlap, so the one whose footprint holds the point is the
    // only one that can fade it.
    // v45: and over layer 5b's flat sites, the same fade over the pad and its
    // shoulder. A flat site and a layer-11 site never overlap.
    if (wp.site_flatten && p.overhang_strength > 0.0f) {
        const int fs = flat_site_at(w, x, z, 0.0f);
        if (fs >= 0) {
            const SeedWorld::FlatSite& f = w.flats[static_cast<size_t>(fs)];
            const float dx = x - f.x, dz = z - f.z;
            p.overhang_strength = p.overhang_strength *
                site_overhang_keep(std::sqrt(dx * dx + dz * dz), f.radius, f.shoulder);
        }
    }
    // The site whose footprint holds the point, once: the fade below and
    // 6e's arches both ask. Sites never overlap.
    const int st = wp.site_stamp ? site_at(w, table, x, z, 0.0f) : -1;
    if (wp.site_flatten && p.overhang_strength > 0.0f) {
        if (st >= 0) {
            const SeedWorld::Site& s = w.sites[static_cast<size_t>(st)];
            const SiteKind& k = table.sites.kinds[static_cast<size_t>(s.kind)];
            // An arch is 3D rock over its ground, not a floor: no fade.
            if (k.stamp != SITE_STAMP_NONE && k.stamp != SITE_STAMP_ARCH) {
                const float r = k.stamp == SITE_STAMP_TRENCH ? k.half_width_m : k.radius_m;
                p.overhang_strength = p.overhang_strength *
                    site_overhang_keep(site_shape_distance(w, s, x, z), r, site_shoulder(k));
            }
        }
    }

    DensityColumn c;
    c.x = x;
    c.z = z;
    c.voxel = voxel;
    c.r = r;
    c.h = h;
    c.h_ground = h_ground;
    c.p = p;
    c.site = st;
    c.arch = st >= 0 && table.sites.kinds[static_cast<size_t>(w.sites[static_cast<size_t>(st)].kind)].stamp ==
                            SITE_STAMP_ARCH;
    return c;
}

float density_at(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                 const DensityColumn& c, float y) {
    const float x = c.x, z = c.z, r = c.r, h = c.h, h_ground = c.h_ground, voxel = c.voxel;
    const BiomeProfile& p = c.p;
    const int st = c.site;
    float d = layer6_density(x, y, z, h, p, wp.overhang_freq, wp.overhang_scale,
                             wp.cave_freq, wp.cave_carve, w.s_overhang, w.s_cave, voxel);

    // v29, ADR-015 layer 1b: the ring's face, as a cut in the density. After
    // layer 6 so the band is measured against the surface a player actually
    // meets, which is layer 6's and not the heightfield's.
    if (w.wall_crest_m > 0.0f) {
        d = wall_face_carve(d, h_ground, x, y, z, r * wp.radius,
                            wall_params(w, table), voxel);
    }

    // ADR-021 6e: strata, after layer 6 so the band is the surface a player
    // meets (the ring face's own reasoning), and an arch's rib over its site.
    if (p.strata_m > 0.0f) {
        d = strata_carve(d, x, y, z, p.strata_m, table.strata_period, table.strata_tilt,
                         w.s_overhang + kStrataSalt, voxel);
    }
    if (st >= 0) {
        const SeedWorld::Site& s = w.sites[static_cast<size_t>(st)];
        const SiteKind& k = table.sites.kinds[static_cast<size_t>(s.kind)];
        if (k.stamp == SITE_STAMP_ARCH && s.seg_count > 0) {
            const SeedWorld::SiteSeg& g = w.site_segs[static_cast<size_t>(s.seg_begin)];
            d = site_arch_density(d, x, y, z, g.ax, g.az, g.bx, g.bz, s.level, k.half_width_m,
                                  w.s_overhang + kArchSalt, voxel);
        }
    }

    // Layer 7 last, and outside cave_depth_mask entirely. Every other carve in
    // this function is forbidden to reach the surface; this one exists to.
    if (!w.entrances.empty()) {
        const float sd = cave_wall_sd(nearest_entrance(w, wp, x, y, z), x, y, z,
                                      w.cave_wall_amp, w.cave_wall_freq, w.s_entrance, voxel,
                                      wp.entrance_falloff);
        if (sd < 0.0f) {
            d = entrance_carve(d, sd, wp.entrance_falloff, wp.cave_carve);
        }
    }
    return d;
}

float terrain_density(const SeedWorld& w, const WorldParams& wp,
                      const ArchetypeTable& table, float x, float y, float z, float voxel) {
    return density_at(w, wp, table, density_column(w, wp, table, x, z, voxel), y);
}

int biome_mix(const SeedWorld& w, const WorldParams& wp, float x, float z,
              int* biome, float* weight) {
    const float wx = x + wp.warp_amp * fbm(x * wp.warp_freq, z * wp.warp_freq, 2, 2.0f, 0.5f, w.s_wx);
    const float wz = z + wp.warp_amp * fbm(x * wp.warp_freq, z * wp.warp_freq, 2, 2.0f, 0.5f, w.s_wz);
    int   idx[4];
    float dist[4];
    float d5 = 3.4e38f;
    const int found = w.lookup.nearest4(w.pts, wx, wz, idx, dist, &d5);
    float wsum = 0.0f, wall = 0.0f;
    float wt[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    int   bb[4] = {-1, -1, -1, -1};
    for (int k = 0; k < found; ++k) {
        const float wk = blend_weight(dist[k], dist[0], d5, wp.blend_width);
        wall = wall + wk;
        const int b = w.biome[idx[k]];
        if (b < 0 || wk <= 0.0f) continue;
        bb[k] = b;
        wt[k] = wk;
        wsum = wsum + wk;
    }
    const float div = blend_divisor(wsum, wall);
    int n = 0;
    for (int k = 0; k < found; ++k) {
        if (bb[k] < 0) continue;
        biome[n] = bb[k];
        weight[n] = div > 0.0f ? wt[k] / div : 0.0f;
        ++n;
    }
    return n;
}

// Where the REAL surface is at (x, z), near the 2.5D height h. Layer 6's
// overhang term moves the ground off h by up to strength * overhang_scale, a
// few metres in a forest. Testing for air and rock 0.75 m either side of h
// rejected 80% of forest candidates that had passed everything else
// (validate --tree-reasons). So bracket the crossing within that
// displacement, walking down from above it in 1 m steps, and bisect.
// False when there is rock at the top of the bracket or none inside it.
// Layers 8 and 9 both stand on it; the arithmetic is layer 8's, moved.
static bool real_ground(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                        float x, float z, float h, int nb, const int* bio, const float* bw, float& ground) {
    float ov = 0.0f;
    for (int k = 0; k < nb; ++k) ov = ov + bw[k] * table[bio[k]].overhang_strength;
    ov = ov * wp.overhang_scale + 1.0f;
    float y_air = h + ov;
    if (terrain_density(w, wp, table, x, y_air, z) > 0.0f) return false;
    float y_rock = y_air;
    bool found = false;
    while (y_rock > h - ov) {
        y_rock = y_rock - 1.0f;
        if (terrain_density(w, wp, table, x, y_rock, z) > 0.0f) { found = true; break; }
        y_air = y_rock;
    }
    if (!found) return false;
    for (int it = 0; it < 8; ++it) {
        const float ym = 0.5f * (y_air + y_rock);
        if (terrain_density(w, wp, table, x, ym, z) > 0.0f) y_rock = ym; else y_air = ym;
    }
    ground = y_rock;
    // v38: and a SINGLE surface there. Where layer 6's term nearly cancels
    // the vertical gradient (an overhang's lip) the density can cross zero
    // more than once inside the bracket, and the bisection lands on any of
    // them: v38 stood a stone 1.5 cm under a skin of rock 5 cm over it
    // (validate's forage seat test, seed 24301072914). What every caller is
    // promised -- and validate asserts -- is air 5 cm up and rock 5 cm down,
    // so that is tested here rather than hoped for.
    if (terrain_density(w, wp, table, x, ground + 0.05f, z) > 0.0f ||
        terrain_density(w, wp, table, x, ground - 0.05f, z) <= 0.0f) return false;
    return true;
}

// --- layer 8: trees -----------------------------------------------------------
// Cheapest test first. Most candidate cells are in a clearing or a treeless
// biome and are rejected on the blend and the patch noise alone; the height,
// slope and surface checks only run for the cells that survive those.
bool tree_at_cell(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                  int i, int j, TreeInstance& out, int* reason) {
#define TREE_NO(r) do { if (reason) *reason = (r); return false; } while (0)
    const TreeTable& tt = table.trees;
    const size_t ns = tt.species.size();
    if (ns == 0) TREE_NO(TREE_NO_LAND);

    const float u_x = tree_unit(tree_hash(i, j, w.s_trees, 0u));
    const float u_z = tree_unit(tree_hash(i, j, w.s_trees, 1u));
    // Jitter inside the middle 80% of the cell: trunks never closer than a
    // fifth of a cell (0.8 m at 4 m), so two never stand in one another.
    const float x = (static_cast<float>(i) + 0.1f + 0.8f * u_x) * tt.cell;
    const float z = (static_cast<float>(j) + 0.1f + 0.8f * u_z) * tt.cell;
    if (x * x + z * z > wp.radius * wp.radius) TREE_NO(TREE_OUTSIDE);

    int   bio[4];
    float bw[4];
    const int nb = biome_mix(w, wp, x, z, bio, bw);
    if (nb == 0) TREE_NO(TREE_NO_LAND);
    // Sharpen the blend for trees. Heights need the full 500 m blend; trees
    // do not, and with it a forest neighbour still carried enough weight at
    // the CENTRE of a rift cell to grow 14 trees a hectare there. Each weight
    // to an integer power, renormalised: still continuous at a border, where
    // equal weights stay equal, but a biome's trees keep to its own ground.
    // Kept to the land share: a coastal fade stays a coastal fade.
    {
        float land = 0.0f, sharp = 0.0f;
        float sw[4];
        for (int k = 0; k < nb; ++k) {
            land = land + bw[k];
            float p = 1.0f;
            for (int e = 0; e < tt.blend_sharpen; ++e) p = p * bw[k];
            sw[k] = p;
            sharp = sharp + p;
        }
        if (sharp > 0.0f) {
            for (int k = 0; k < nb; ++k) bw[k] = sw[k] / sharp * land;
        }
    }

    // Density and cover blend across a border like every other biome property.
    // The patch is evaluated per biome and mixed, rather than with mixed cover,
    // so each biome's own patches carry on to its edge instead of reshaping.
    float density = 0.0f;
    for (int k = 0; k < nb; ++k) {
        const BiomeArchetype& a = table[bio[k]];
        if (a.tree_density <= 0.0f) continue;
        const float patch = tree_patch(x, z, tt.patch_freq, a.tree_cover, tt.patch_edge, w.s_tree_patch);
        density = density + bw[k] * a.tree_density * patch;
    }
    if (density <= 0.0f) TREE_NO(TREE_CLEARING);
    const float u_keep = tree_unit(tree_hash(i, j, w.s_trees, 2u));
    if (u_keep >= density) TREE_NO(TREE_ROLL);
    // A flat site is a glade: kept clear, with room past its shoulder.
    // ONE question, not three (ADR-015 decision 6): a flat site's pad, the
    // ring, a cave mouth and a layer-11 site are all ground another layer has
    // claimed, and a new claimant must not mean a new call in seven places.
    if (ground_claimed(w, table, x, z, table.flats.tree_clear)) TREE_NO(TREE_FLAT);
    // A cave mouth is kept clear like a glade (counted with them): a tree in
    // the bowl hid it, and a meadows mouth is meant to be seen from afar.

    // The ground. Shore, slope and river first: they need only heights.
    const float r = std::sqrt(x * x + z * z) / wp.radius;
    const float h = terrain_height(w, wp, table, x, z, r);
    if (h < table.sea_level + tt.shore) TREE_NO(TREE_SHORE);
    const float e = 0.5f * tt.cell;
    const float hx = terrain_height(w, wp, table, x + e, z, r) - terrain_height(w, wp, table, x - e, z, r);
    const float hz = terrain_height(w, wp, table, x, z + e, r) - terrain_height(w, wp, table, x, z - e, r);
    const float slope2 = (hx * hx + hz * hz) / (4.0f * e * e);
    if (slope2 > tt.max_slope * tt.max_slope) TREE_NO(TREE_SLOPE);
    // Layer 5's channels are DRY VALLEYS since rivers were shelved (ADR-021
    // decision 7), so nothing keeps clear of them any more (v48): a valley
    // grows trees, rocks and forage like the land beside it. Before v48 they
    // were kept clear as water, which left a 70 m bare strip down every one.

    // Which species: biome weight times altitude fit. The fit is what moves
    // a forest from oak to fir uphill, and what makes the treeline.
    float total = 0.0f;
    float fit_of[64];
    float wsp[64];
    const size_t nsp = ns < 64 ? ns : 64;
    for (size_t s = 0; s < nsp; ++s) {
        float ws = 0.0f;
        for (int k = 0; k < nb; ++k) {
            const BiomeArchetype& a = table[bio[k]];
            if (a.tree_density <= 0.0f) continue;
            ws = ws + bw[k] * a.tree_species[s];
        }
        const TreeSpecies& sp = tt.species[s];
        fit_of[s] = tree_altitude_fit(h - table.sea_level, sp.alt_lo, sp.alt_hi, tt.altitude_ramp);
        wsp[s] = ws * fit_of[s];
        total = total + wsp[s];
    }
    if (total <= 0.0f) TREE_NO(TREE_ALTITUDE);
    // The fit also thins: where every candidate species fits badly the cell
    // is usually rejected, so a treeline fades rather than stopping at a wall.
    float best_fit = 0.0f;
    for (size_t s = 0; s < nsp; ++s) {
        if (wsp[s] > 0.0f && fit_of[s] > best_fit) best_fit = fit_of[s];
    }
    if (tree_unit(tree_hash(i, j, w.s_trees, 3u)) >= best_fit) TREE_NO(TREE_FIT_ROLL);

    const float u_sp = tree_unit(tree_hash(i, j, w.s_trees, 4u)) * total;
    size_t pick = nsp;
    float acc = 0.0f;
    for (size_t s = 0; s < nsp; ++s) {
        if (wsp[s] <= 0.0f) continue;
        acc = acc + wsp[s];
        pick = s;
        if (u_sp < acc) break;
    }
    if (pick >= nsp) TREE_NO(TREE_ALTITUDE);

    // Stand the trunk on the REAL surface (real_ground, above).
    float ground = 0.0f;
    if (!real_ground(w, wp, table, x, z, h, nb, bio, bw, ground)) TREE_NO(TREE_SURFACE);
    // No roof: a tree under an overhang would grow through it.
    if (terrain_density(w, wp, table, x, ground + 3.0f, z) > 0.0f) TREE_NO(TREE_SURFACE);
    if (terrain_density(w, wp, table, x, ground + 8.0f, z) > 0.0f) TREE_NO(TREE_SURFACE);

    const TreeSpecies& sp = tt.species[pick];
    const float u_h = tree_unit(tree_hash(i, j, w.s_trees, 5u));
    // Stunted towards the ends of its band: 55% of full size at the edge.
    const float stunt = 0.55f + 0.45f * fit_of[pick];
    out.x = x;
    out.y = ground;
    out.z = z;
    // ADR-021 phase 6: the biomes' own scale on this species, weighted by
    // each one's share of it -- the same weights that picked it -- so a tree
    // on a border between an old-growth wood and a meadow is between them.
    float sc_w = 0.0f, sc_sum = 0.0f;
    for (int k = 0; k < nb; ++k) {
        const BiomeArchetype& a = table[bio[k]];
        if (a.tree_density <= 0.0f || pick >= a.tree_species.size()) continue;
        const float wk = bw[k] * a.tree_species[pick];
        sc_w = sc_w + wk;
        sc_sum = sc_sum + wk * a.tree_scale[pick];
    }
    const float scale = sc_w > 0.0f ? sc_sum / sc_w : 1.0f;
    out.height = (sp.height_min + (sp.height_max - sp.height_min) * u_h) * stunt * scale;
    out.yaw01 = tree_unit(tree_hash(i, j, w.s_trees, 6u));
    out.lean01 = tree_unit(tree_hash(i, j, w.s_trees, 7u));
    out.id = tree_id(i, j);
    out.species = static_cast<uint16_t>(pick);
    out.variant = static_cast<uint16_t>(tree_hash(i, j, w.s_trees, 8u) & 0xFFu);
    if (reason) *reason = TREE_KEPT;
    return true;
#undef TREE_NO
}

void trees_in_cells(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                    int i0, int j0, int i1, int j1, std::vector<TreeInstance>& out) {
    TreeInstance t;
    for (int j = j0; j < j1; ++j) {
        for (int i = i0; i < i1; ++i) {
            if (tree_at_cell(w, wp, table, i, j, t)) out.push_back(t);
        }
    }
}

// --- layer 9: rocks -------------------------------------------------------------
// Layer 8's shape: hashed rolls per cell, biome properties blended across a
// border, the real surface. Then two exclusions the trees do not need: a
// rock keeps clear of every trunk (trees are pinned, so rocks give way), and
// a kind keeps clear of every kind of HIGHER priority -- which is what "a
// boulder keeps clear of every outcrop" became once rocks were a list.
bool rock_at_cell(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                  int kind, int i, int j, RockInstance& out, int* reason) {
#define ROCK_NO(r) do { if (reason) *reason = (r); return false; } while (0)
    const RockTable& rt = table.rocks;
    if (!rt.present || kind < 0 || static_cast<size_t>(kind) >= rt.kinds.size()) ROCK_NO(ROCK_NO_LAND);
    const RockKind& rc = rt.kinds[static_cast<size_t>(kind)];
    const uint32_t k0 = static_cast<uint32_t>(kind) * 16u;   // each kind its own rolls

    const float u_x = tree_unit(tree_hash(i, j, w.s_rocks, k0 + 0u));
    const float u_z = tree_unit(tree_hash(i, j, w.s_rocks, k0 + 1u));
    const float x = (static_cast<float>(i) + 0.1f + 0.8f * u_x) * rc.cell;
    const float z = (static_cast<float>(j) + 0.1f + 0.8f * u_z) * rc.cell;
    if (x * x + z * z > wp.radius * wp.radius) ROCK_NO(ROCK_OUTSIDE);

    // ADR-015 decision 5's two exceptions, and since phase 4 the stone that
    // makes a site visible: a kind BOUND to a site grows only inside one.
    // FIRST, because it is one bin lookup where everything under it is a
    // biome blend or a field evaluation; the rolls are keyed rather than
    // sequential (k0 + n), so moving a test changes nothing it draws.
    if (rc.site >= 0) {
        const float sd = site_distance_at(w, table, x, z, rc.site, -3.4e38f);
        if (sd > rc.site_margin_m)
            ROCK_NO(ROCK_CLEARING);
        // ADR-021 phase 6c: a kerb, a stone circle, a colonnade -- a band
        // round the site's own middle. site_distance_at measures from the
        // footprint's edge (radius + shoulder), so that is added back.
        if (rc.site_ring_hi > 0.0f) {
            const SiteKind& sk = table.sites.kinds[static_cast<size_t>(rc.site)];
            const float from_mid = sd + sk.radius_m + site_shoulder(sk);
            if (from_mid < rc.site_ring_lo || from_mid > rc.site_ring_hi) ROCK_NO(ROCK_CLEARING);
        }
    }

    // v30: a kind BOUND TO THE RING grows on the talus apron and nowhere
    // else, which is the same shape as `site` above and tested in the same
    // place and for the same reason -- a bin-free arithmetic test before
    // anything that costs a field evaluation. `talus_t` is how far out the
    // apron it stands, 0 at the foot and 1 at the toe, and it is what grades
    // the blocks: big ones roll further.
    float talus_t = 0.0f;
    if (rc.on_wall) {
        if (w.r_wall_m <= 0.0f || !table.wall.present) ROCK_NO(ROCK_CLEARING);
        const WallParams wpar = wall_params(w, table);
        if (wpar.talus_rise_m <= 0.0f) ROCK_NO(ROCK_CLEARING);
        const float r_m = std::sqrt(x * x + z * z);
        const float hw  = wpar.half_width;
        const float rch = wpar.talus_run_m * (1.0f + wpar.talus_vary);
        const float d0 = r_m > wpar.r_wall_m ? r_m - wpar.r_wall_m : wpar.r_wall_m - r_m;
        if (d0 >= hw + wpar.wander_m + rch) ROCK_NO(ROCK_CLEARING);
        const float rw = wall_ring_radius(x, z, r_m, wpar);
        const float d = r_m > rw ? r_m - rw : rw - r_m;
        // OUTSIDE the ring only: the apron is at its outer foot, and the
        // inner face is a different cliff with its own ground.
        if (r_m < rw || d < hw) ROCK_NO(ROCK_CLEARING);
        // The apron's OWN reach in this column, modulation and all, so a
        // block never stands on bare meadow past a small cone's toe.
        const float ap = wall_talus(0.0f, x, z, d, wpar, 0.0f);
        if (ap <= 0.25f) ROCK_NO(ROCK_CLEARING);
        talus_t = (d - hw) / rch;
        if (talus_t > 1.0f) talus_t = 1.0f;
    }

    int   bio[4];
    float bw[4];
    const int nb = biome_mix(w, wp, x, z, bio, bw);
    if (nb == 0) ROCK_NO(ROCK_NO_LAND);
    {
        float land = 0.0f, sharp = 0.0f;
        float sw[4];
        for (int k = 0; k < nb; ++k) {
            land = land + bw[k];
            float p = 1.0f;
            for (int e = 0; e < rt.blend_sharpen; ++e) p = p * bw[k];
            sw[k] = p;
            sharp = sharp + p;
        }
        if (sharp > 0.0f) {
            for (int k = 0; k < nb; ++k) bw[k] = sw[k] / sharp * land;
        }
    }
    float density = 0.0f;
    int dom = 0;
    for (int k = 0; k < nb; ++k) {
        if (bw[k] > bw[dom]) dom = k;
        const BiomeArchetype& a = table[bio[k]];
        const float d = static_cast<size_t>(kind) < a.rock_density.size()
                        ? a.rock_density[static_cast<size_t>(kind)] : 0.0f;
        if (d <= 0.0f) continue;
        // A kind BOUND to a site skips the patch noise. That field exists to
        // clump loose rock into fields and leave the rest of a biome bare --
        // a quarter of meadows is rock patch -- and a site's own stone is
        // already clumped, by the site. Left in, three shrines in four would
        // have had no stone at all and the row would have read as tuning
        // rather than as a rule.
        const float patch = (rc.site >= 0 || rc.on_wall)
            ? 1.0f
            : tree_patch(x, z, rt.patch_freq, a.rock_cover, rt.patch_edge, w.s_rock_patch);
        density = density + bw[k] * d * patch;
    }
    // A RING-BOUND kind takes the ROW's density, not the biomes'. The ring
    // crosses whatever it crosses and rubble under a cliff does not care
    // which, so ten identical per-biome entries would be ten chances to
    // disagree; `dom` above is still the biome, which is what picks the
    // rock's material.
    if (rc.on_wall) density = rc.wall_density;
    if (density <= 0.0f) ROCK_NO(ROCK_CLEARING);
    if (tree_unit(tree_hash(i, j, w.s_rocks, k0 + 2u)) >= density) ROCK_NO(ROCK_ROLL);

    // Sizes skewed to the small end: a cube of a uniform.
    const float u_s = tree_unit(tree_hash(i, j, w.s_rocks, k0 + 3u));
    float size = rc.size_min + (rc.size_max - rc.size_min) * (u_s * u_s * u_s);
    // BIG BLOCKS ROLL FURTHER, which is what sorts a real talus slope: the
    // fines stay against the cliff and the boulders end up at the toe.
    if (rc.on_wall) size = size * (rc.wall_grade + (1.0f - rc.wall_grade) * talus_t);
    const float rad = 0.45f * size;

    // A kind BOUND to a site is that site's own furniture -- the stone that
    // makes a shrine a shrine -- so it is exempt from THAT kind's claim and
    // from no other. Without the exemption a site-bound kind is excluded by
    // the very site it belongs to and grows nothing at all, in silence.
    if (ground_claimed(w, table, x, z, table.flats.tree_clear + rad, rc.site, rc.on_wall))
        ROCK_NO(ROCK_FLAT);
    const float r = std::sqrt(x * x + z * z) / wp.radius;
    const float h = terrain_height(w, wp, table, x, z, r);
    // RockTable::shore only ever says "above". "Tin beds only below sea
    // level" is the other half of decision 5's rule, and the site test does
    // not carry it -- an aqueduct's banks are dry. A kind that asks for
    // below_sea_m does not ask for the shore.
    if (rc.below_sea_m <= 0.0f && h < table.sea_level + rt.shore) ROCK_NO(ROCK_SHORE);
    const float e = rad > 1.0f ? rad : 1.0f;
    const float h_xp = terrain_height(w, wp, table, x + e, z, r), h_xm = terrain_height(w, wp, table, x - e, z, r);
    const float h_zp = terrain_height(w, wp, table, x, z + e, r), h_zm = terrain_height(w, wp, table, x, z - e, r);
    const float hx = h_xp - h_xm;
    const float hz = h_zp - h_zm;
    const float slope = std::sqrt((hx * hx + hz * hz) / (4.0f * e * e));
    // How far the ground falls below the centre at the footprint's edge: the
    // lowest of the four, which a slope estimate misses on a crest, where
    // opposite sides cancel and the ground still falls away all round.
    float lowest = h_xp;
    if (h_xm < lowest) lowest = h_xm;
    if (h_zp < lowest) lowest = h_zp;
    if (h_zm < lowest) lowest = h_zm;
    const float drop = h > lowest ? h - lowest : 0.0f;
    if (slope > rc.max_slope) ROCK_NO(ROCK_SLOPE);
    if (rc.slope_hi > rc.slope_lo) {
        float want = (slope - rc.slope_lo) / (rc.slope_hi - rc.slope_lo);
        want = want < 0.0f ? 0.0f : (want > 1.0f ? 1.0f : want);
        if (tree_unit(tree_hash(i, j, w.s_rocks, k0 + 4u)) >= want) ROCK_NO(ROCK_SLOPE);
    }
    // No river clearance since v48: see tree_at_cell.

    float ground = 0.0f;
    if (!real_ground(w, wp, table, x, z, h, nb, bio, bw, ground)) ROCK_NO(ROCK_SURFACE);
    // No roof over it.
    if (terrain_density(w, wp, table, x, ground + size + 1.0f, z) > 0.0f) ROCK_NO(ROCK_SURFACE);

    // Clear of every trunk: the tree cells whose jitter box can reach.
    {
        const float tc = table.trees.cell;
        const float reach = rad + 0.6f;
        const int ti0 = static_cast<int>(std::floor((x - reach) / tc));
        const int ti1 = static_cast<int>(std::floor((x + reach) / tc));
        const int tj0 = static_cast<int>(std::floor((z - reach) / tc));
        const int tj1 = static_cast<int>(std::floor((z + reach) / tc));
        for (int tj = tj0; tj <= tj1; ++tj) {
            for (int ti = ti0; ti <= ti1; ++ti) {
                TreeInstance t;
                if (!tree_at_cell(w, wp, table, ti, tj, t)) continue;
                const float dx = t.x - x, dz = t.z - z;
                if (dx * dx + dz * dz < reach * reach) ROCK_NO(ROCK_TREE);
            }
        }
    }
    // Clear of every kind of HIGHER priority. One axis, stated per kind: the
    // small loose thing gives way to the big fixed one, so a boulder gives
    // way to an outcrop and to an ore node and nothing gives way to a
    // boulder. The comparison is STRICT, so two kinds of equal priority
    // never scan each other and the recursion terminates -- but note it is
    // as deep as there are distinct priority LEVELS, not one: a boulder
    // scans the outcrop grid, and resolving an outcrop scans every ore
    // grid in turn. Three levels is what the shipping table costs.
    for (size_t q = 0; q < rt.kinds.size(); ++q) {
        const RockKind& oc = rt.kinds[q];
        if (oc.priority <= rc.priority) continue;
        const float reach = rad + 0.45f * oc.size_max;
        const int oi0 = static_cast<int>(std::floor((x - reach) / oc.cell));
        const int oi1 = static_cast<int>(std::floor((x + reach) / oc.cell));
        const int oj0 = static_cast<int>(std::floor((z - reach) / oc.cell));
        const int oj1 = static_cast<int>(std::floor((z + reach) / oc.cell));
        for (int oj = oj0; oj <= oj1; ++oj) {
            for (int oi = oi0; oi <= oi1; ++oi) {
                RockInstance o;
                if (!rock_at_cell(w, wp, table, static_cast<int>(q), oi, oj, o)) continue;
                const float dx = o.x - x, dz = o.z - z;
                const float lim = rad + 0.45f * o.size;
                if (dx * dx + dz * dz < lim * lim) ROCK_NO(ROCK_GIVE_WAY);
            }
        }
    }

    // "Tin beds only below sea level", measured where the node actually
    // SITS rather than on the 2.5D height. The two are different wherever
    // layer 6's overhang term lifts the real surface above terrain_height,
    // and a node whose base is above the waterline is not a drowned one
    // however the heightfield reads -- 72 of them over 200 seeds, found by
    // a check that measured the thing the player sees instead of the thing
    // the placement happened to test.
    if (rc.below_sea_m > 0.0f &&
        ground - drop - rc.sink * size > table.sea_level - rc.below_sea_m) ROCK_NO(ROCK_SHORE);
    // v34: a bank within reach (RockKind::shore_within_m). Sixteen bearings
    // as fixed unit vectors -- no angle, so no libm -- stepped a metre at a
    // time, the first standable ground ending the search. Only the rare
    // kinds that ask pay for it, and only once every cheaper test passed.
    if (rc.shore_within_m > 0.0f) {
        static const float c1 = 0.92387953f, s1 = 0.38268343f, dg = 0.70710678f;
        static const float bx[16] = {1.0f, c1, dg, s1, 0.0f, -s1, -dg, -c1, -1.0f, -c1, -dg, -s1, 0.0f, s1, dg, c1};
        static const float bz[16] = {0.0f, s1, dg, c1, 1.0f, c1, dg, s1, 0.0f, -s1, -dg, -c1, -1.0f, -c1, -dg, -s1};
        const float stand = table.sea_level - rc.shore_depth_m;
        bool bank = false;
        for (int a = 0; a < 16 && !bank; ++a) {
            for (float d = 1.0f; d <= rc.shore_within_m && !bank; d += 1.0f) {
                const float qx = x + bx[a] * d, qz = z + bz[a] * d;
                const float qr = std::sqrt(qx * qx + qz * qz) / wp.radius;
                if (terrain_height(w, wp, table, qx, qz, qr) >= stand) bank = true;
            }
        }
        if (!bank) ROCK_NO(ROCK_SHORE);
    }

    // Set below the LOWEST ground under the footprint, not the centre's: on
    // a slope or a crest the ground falls away at the edge, and a rock set
    // from its centre showed its whole face there -- an outcrop read as a
    // block standing on the hill, not bedrock coming out of it.
    out.x = x;
    out.y = ground - drop - rc.sink * size;
    out.z = z;
    out.ground = ground;
    out.size = size;
    out.yaw01 = tree_unit(tree_hash(i, j, w.s_rocks, k0 + 5u));
    out.tilt01 = tree_unit(tree_hash(i, j, w.s_rocks, k0 + 6u));
    out.id = rock_id(kind, i, j);
    out.kind = static_cast<uint16_t>(kind);
    out.variant = static_cast<uint8_t>(tree_hash(i, j, w.s_rocks, k0 + 7u) & 0xFFu);
    out.biome = static_cast<uint16_t>(bio[dom]);
    if (reason) *reason = ROCK_KEPT;
    return true;
#undef ROCK_NO
}

void rocks_in_cells(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                    int kind, int i0, int j0, int i1, int j1, std::vector<RockInstance>& out) {
    RockInstance r;
    for (int j = j0; j < j1; ++j) {
        for (int i = i0; i < i1; ++i) {
            if (rock_at_cell(w, wp, table, kind, i, j, r)) out.push_back(r);
        }
    }
}

// --- layer 10: forage -------------------------------------------------------------
// Layer 8's shape again: hashed rolls per cell, the biome blend sharpened,
// the real surface. Every roll a plant makes is keyed by the plant and its
// try, never by how many came before, so rejecting one plant moves no other.
// Each species keys its rolls from its own base: 128 per species.
bool forage_at_cell(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                    int species, int i, int j, std::vector<ForageInstance>& out, int* reason) {
#define FORAGE_NO(r) do { if (reason) *reason = (r); return false; } while (0)
    const ForageTable& ft = table.forage;
    if (!ft.present || species < 0 || static_cast<size_t>(species) >= ft.species.size()) FORAGE_NO(FORAGE_NO_LAND);
    const ForageSpecies& sp = ft.species[static_cast<size_t>(species)];
    const uint32_t k0 = static_cast<uint32_t>(species) * 128u;

    // The patch's middle, inside the middle 70% of the cell: a patch never
    // reaches its neighbour's (patch_radius is under a quarter cell).
    const float u_x = tree_unit(tree_hash(i, j, w.s_forage, k0 + 0u));
    const float u_z = tree_unit(tree_hash(i, j, w.s_forage, k0 + 1u));
    const float cx = (static_cast<float>(i) + 0.15f + 0.7f * u_x) * sp.cell;
    const float cz = (static_cast<float>(j) + 0.15f + 0.7f * u_z) * sp.cell;
    if (cx * cx + cz * cz > wp.radius * wp.radius) FORAGE_NO(FORAGE_OUTSIDE);

    int   bio[4];
    float bw[4];
    const int nb = biome_mix(w, wp, cx, cz, bio, bw);
    if (nb == 0) FORAGE_NO(FORAGE_NO_LAND);
    {
        float land = 0.0f, sharp = 0.0f;
        float sw[4];
        for (int k = 0; k < nb; ++k) {
            land = land + bw[k];
            float p = 1.0f;
            for (int e = 0; e < ft.blend_sharpen; ++e) p = p * bw[k];
            sw[k] = p;
            sharp = sharp + p;
        }
        if (sharp > 0.0f) {
            for (int k = 0; k < nb; ++k) bw[k] = sw[k] / sharp * land;
        }
    }
    float density = 0.0f;
    for (int k = 0; k < nb; ++k) {
        const BiomeArchetype& a = table[bio[k]];
        if (static_cast<size_t>(species) < a.forage.size())
            density = density + bw[k] * a.forage[static_cast<size_t>(species)];
    }
    if (density <= 0.0f) FORAGE_NO(FORAGE_NONE);
    const float u_keep = tree_unit(tree_hash(i, j, w.s_forage, k0 + 2u));
    if (u_keep >= density) FORAGE_NO(FORAGE_ROLL);
    // Glades and cave mouths stay clear, as they do of trees.
    if (ground_claimed(w, table, cx, cz, table.flats.tree_clear + sp.patch_radius)) FORAGE_NO(FORAGE_CLEAR);

    // The ground under the patch: shore, then slope over the patch's width.
    const float r = std::sqrt(cx * cx + cz * cz) / wp.radius;
    const float h = terrain_height(w, wp, table, cx, cz, r);
    if (h < table.sea_level + sp.shore) FORAGE_NO(FORAGE_SHORE);
    const float e = sp.patch_radius + 1.0f;
    const float hx = terrain_height(w, wp, table, cx + e, cz, r) - terrain_height(w, wp, table, cx - e, cz, r);
    const float hz = terrain_height(w, wp, table, cx, cz + e, r) - terrain_height(w, wp, table, cx, cz - e, r);
    const float slope = std::sqrt((hx * hx + hz * hz) / (4.0f * e * e));
    // Gentler ground holds more: the keep chance is density x (1 - slope / max).
    const float fit = 1.0f - slope / sp.max_slope;
    if (fit <= 0.0f) FORAGE_NO(FORAGE_SLOPE);
    if (u_keep >= density * fit) FORAGE_NO(FORAGE_SLOPE);
    // No river clearance since v48: see tree_at_cell.

    // What a plant must keep clear of, gathered once for the patch: every
    // trunk and rock whose footprint can reach it. Trees and rocks are
    // pinned; a plant gives way.
    // A trunk keeps 1.4 m: its root flare spreads to about twice its radius
    // at the ground, and its roots further (engine/trees, root_flare).
    const float kTrunkClear = 1.4f;
    // A species that grows only near trees (fallen branches) looks as far
    // out as its near_trees_m, so the trunks it must be near are in the
    // same list as the ones it must keep clear of.
    const bool near_trees = sp.near_trees_m > 0.0f;
    const float reach = sp.patch_radius + (near_trees ? sp.near_trees_m : kTrunkClear) + 0.2f;
    std::vector<float> clear;   // x, z, radius
    size_t trunks = 0;          // the first `trunks` triples of `clear` are trees
    {
        const float tc = table.trees.cell;
        const int ti0 = static_cast<int>(std::floor((cx - reach) / tc));
        const int ti1 = static_cast<int>(std::floor((cx + reach) / tc));
        const int tj0 = static_cast<int>(std::floor((cz - reach) / tc));
        const int tj1 = static_cast<int>(std::floor((cz + reach) / tc));
        for (int tj = tj0; tj <= tj1; ++tj) {
            for (int ti = ti0; ti <= ti1; ++ti) {
                TreeInstance t;
                if (!tree_at_cell(w, wp, table, ti, tj, t)) continue;
                clear.push_back(t.x); clear.push_back(t.z); clear.push_back(kTrunkClear);
            }
        }
        trunks = clear.size() / 3;
    }
    if (near_trees && trunks == 0) FORAGE_NO(FORAGE_NO_TREES);
    if (table.rocks.present) {
        for (size_t kind = 0; kind < table.rocks.kinds.size(); ++kind) {
            const RockKind& rc = table.rocks.kinds[kind];
            const float rr = reach + 0.45f * rc.size_max;
            const int ri0 = static_cast<int>(std::floor((cx - rr) / rc.cell));
            const int ri1 = static_cast<int>(std::floor((cx + rr) / rc.cell));
            const int rj0 = static_cast<int>(std::floor((cz - rr) / rc.cell));
            const int rj1 = static_cast<int>(std::floor((cz + rr) / rc.cell));
            for (int rj = rj0; rj <= rj1; ++rj) {
                for (int ri = ri0; ri <= ri1; ++ri) {
                    RockInstance rk;
                    if (!rock_at_cell(w, wp, table, static_cast<int>(kind), ri, rj, rk)) continue;
                    clear.push_back(rk.x); clear.push_back(rk.z); clear.push_back(0.5f * rk.size + 0.2f);
                }
            }
        }
    }

    const uint32_t u_n = tree_hash(i, j, w.s_forage, k0 + 3u);
    const int span = sp.plants_max - sp.plants_min + 1;
    const int want = sp.plants_min + static_cast<int>(tree_unit(u_n) * static_cast<float>(span));
    const size_t first = out.size();
    float px[4], pz[4];
    int placed = 0;
    for (int p = 0; p < want && p < 4; ++p) {
        const uint32_t kp = k0 + 8u + static_cast<uint32_t>(p) * 16u;
        // A spot in the disc by rejection: two uniforms in the square, kept
        // inside the circle and clear of the plants already placed.
        bool ok = false;
        float x = cx, z = cz;
        for (int t = 0; t < 6 && !ok; ++t) {
            const uint32_t kt = kp + static_cast<uint32_t>(t) * 2u;
            const float dx = 2.0f * tree_unit(tree_hash(i, j, w.s_forage, kt)) - 1.0f;
            const float dz = 2.0f * tree_unit(tree_hash(i, j, w.s_forage, kt + 1u)) - 1.0f;
            if (dx * dx + dz * dz > 1.0f) continue;
            x = cx + dx * sp.patch_radius;
            z = cz + dz * sp.patch_radius;
            ok = true;
            for (int q = 0; q < placed && ok; ++q) {
                const float ex = x - px[q], ez = z - pz[q];
                if (ex * ex + ez * ez < sp.spacing * sp.spacing) ok = false;
            }
            for (size_t c = 0; c + 2 < clear.size() && ok; c += 3) {
                const float ex = x - clear[c], ez = z - clear[c + 1], lim = clear[c + 2] + 0.2f;
                if (ex * ex + ez * ez < lim * lim) ok = false;
            }
            if (ok && near_trees) {
                bool under = false;
                const float nm = sp.near_trees_m;
                for (size_t c = 0; c < trunks && !under; ++c) {
                    const float ex = x - clear[3 * c], ez = z - clear[3 * c + 1];
                    if (ex * ex + ez * ez <= nm * nm) under = true;
                }
                if (!under) ok = false;
            }
        }
        if (!ok) continue;
        const float hp = terrain_height(w, wp, table, x, z, r);
        if (hp < table.sea_level + sp.shore) continue;
        float ground = 0.0f;
        if (!real_ground(w, wp, table, x, z, hp, nb, bio, bw, ground)) continue;
        // No roof: a plant under an overhang would grow through it.
        if (terrain_density(w, wp, table, x, ground + 1.5f, z) > 0.0f) continue;
        ForageInstance f;
        f.x = x;
        f.y = ground;
        f.z = z;
        f.yaw01 = tree_unit(tree_hash(i, j, w.s_forage, kp + 12u));
        f.size01 = tree_unit(tree_hash(i, j, w.s_forage, kp + 13u));
        f.id = forage_id(species, p, i, j);
        f.species = static_cast<uint16_t>(species);
        f.plant = static_cast<uint8_t>(p);
        f.variant = static_cast<uint8_t>(tree_hash(i, j, w.s_forage, kp + 14u) & 0xFFu);
        out.push_back(f);
        px[placed] = x;
        pz[placed] = z;
        ++placed;
    }
    if (out.size() == first) FORAGE_NO(FORAGE_SURFACE);
    if (reason) *reason = FORAGE_KEPT;
    return true;
#undef FORAGE_NO
}

void forage_in_cells(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                     int species, int i0, int j0, int i1, int j1, std::vector<ForageInstance>& out) {
    for (int j = j0; j < j1; ++j)
        for (int i = i0; i < i1; ++i) forage_at_cell(w, wp, table, species, i, j, out);
}

// Signed distance to the nearest shaft wall, through the XZ bin grid. Shafts
// are near-vertical, so binning them in the plane the way the rivers are
// leaves very few candidates per sample.
float nearest_entrance(const SeedWorld& w, const WorldParams& wp,
                       float x, float y, float z) {
    if (w.entrances.empty()) return 3.4e38f;
    const float R = wp.radius;
    const int gx = std::min(w.egrid_n - 1, std::max(0, static_cast<int>((x + R) / w.egrid_cell)));
    const int gz = std::min(w.egrid_n - 1, std::max(0, static_cast<int>((z + R) / w.egrid_cell)));
    float best = 3.4e38f;
    for (int j = gz - 1; j <= gz + 1; ++j) {
        if (j < 0 || j >= w.egrid_n) continue;
        for (int i = gx - 1; i <= gx + 1; ++i) {
            if (i < 0 || i >= w.egrid_n) continue;
            const std::vector<int>& bin = w.egrid[static_cast<size_t>(j) * w.egrid_n + i];
            for (size_t m = 0; m < bin.size(); ++m) {
                const SeedWorld::EntranceSeg& e = w.entrances[bin[m]];
                const float sd = entrance_tube_sd(x, y, z,
                                                  e.ax, e.ay, e.az, e.ra,
                                                  e.bx, e.by, e.bz, e.rb);
                if (sd < best) best = sd;
            }
        }
    }
    return best;
}

// --- layer 5: trace the drainage -------------------------------------------
//
// Steepest descent on a raw heightfield gets stuck in every local minimum, so
// the surface is depression-filled first (priority flood). That buys more than
// convenience: the flood pops cells in order of spill height, so the cell that
// relaxes a neighbour is always downstream of it. Taking that as the flow
// direction makes "descends monotonically and terminates in ocean" true by
// construction rather than something to test for and patch up.
void build_rivers(SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table) {
    const int   G = river_grid_n(wp);
    const int   N = G * G;
    const float R = wp.radius;
    const float step = 2.0f * R / G;

    std::vector<float> h(N, 0.0f);
    std::vector<char>  inside(N, 0);
    for (int j = 0; j < G; ++j) {
        const float z = -R + (j + 0.5f) * step;
        for (int i = 0; i < G; ++i) {
            const float x = -R + (i + 0.5f) * step;
            const float rr = std::sqrt(x * x + z * z) / R;
            const int   k = j * G + i;
            if (rr > 1.0f) { h[k] = -1.0e9f; continue; }
            inside[k] = 1;
            h[k] = terrain_base(w, wp, table, x, z, rr);
        }
    }

    std::vector<float> filled(h);
    std::vector<int>   parent(N, -1);
    std::vector<char>  done(N, 0);
    std::vector<int>   order;
    order.reserve(N);

    typedef std::pair<float, int> PQ;
    std::priority_queue<PQ, std::vector<PQ>, std::greater<PQ> > pq;
    for (int k = 0; k < N; ++k) {
        // The sea and everything beyond the rim are the outlets.
        if (!inside[k] || h[k] <= 0.0f) {
            done[k] = 1;
            order.push_back(k);
            pq.push(PQ(h[k], k));
        }
    }

    // Eight-connected, not four. Four-connected flow can only run along the
    // grid axes, so every river comes out as a right-angled staircase -- which
    // is invisible on a contact sheet at 87 m per pixel and unmistakable the
    // moment you look at one seed close up.
    const int dxs[8] = {1, -1, 0, 0, 1, 1, -1, -1};
    const int dzs[8] = {0, 0, 1, -1, 1, -1, 1, -1};
    while (!pq.empty()) {
        const PQ cur = pq.top();
        pq.pop();
        const int k = cur.second, ci = k % G, cj = k / G;
        for (int d = 0; d < 8; ++d) {
            const int ni = ci + dxs[d], nj = cj + dzs[d];
            if (ni < 0 || ni >= G || nj < 0 || nj >= G) continue;
            const int nk = nj * G + ni;
            if (done[nk] || !inside[nk]) continue;
            done[nk] = 1;
            filled[nk] = std::max(h[nk], cur.first);
            parent[nk] = k;              // the cell it spills into: downstream
            order.push_back(nk);
            pq.push(PQ(filled[nk], nk));
        }
    }

    // Upstream area. Children are relaxed after their parent, so walking the
    // flood order backwards visits every cell before the one it drains into.
    std::vector<float> acc(N, 1.0f);
    for (size_t idx = order.size(); idx-- > 0;) {
        const int k = order[idx];
        if (parent[k] >= 0) acc[parent[k]] += acc[k];
    }

    w.rivers.clear();
    for (int k = 0; k < N; ++k) {
        if (!inside[k] || parent[k] < 0) continue;
        if (h[k] <= 0.0f) continue;                 // already at sea
        if (acc[k] < wp.river_threshold) continue;
        const int p = parent[k];
        const int g = parent[p];
        // Corner-cut: run the segment between edge midpoints rather than cell
        // centres. One pass of Chaikin on the flow path, which costs nothing
        // and takes the hard right angles off the grid.
        const float kx = -R + ((k % G) + 0.5f) * step, kz = -R + ((k / G) + 0.5f) * step;
        const float px = -R + ((p % G) + 0.5f) * step, pz = -R + ((p / G) + 0.5f) * step;
        SeedWorld::RiverSeg s;
        s.ax = 0.5f * (kx + px);
        s.az = 0.5f * (kz + pz);
        if (g >= 0) {
            const float gx = -R + ((g % G) + 0.5f) * step, gz = -R + ((g / G) + 0.5f) * step;
            s.bx = 0.5f * (px + gx);
            s.bz = 0.5f * (pz + gz);
        } else {
            s.bx = px;
            s.bz = pz;
        }
        const float f = std::sqrt(acc[k] / wp.river_threshold);
        s.width = std::min(38.0f + 26.0f * f, 170.0f);
        s.depth = std::min(3.0f + 2.4f * f, 17.0f);
        w.rivers.push_back(s);
        w.river_seg_level.push_back(filled[k]);
        w.river_seg_drop.push_back(filled[k] - std::max(0.0f, filled[p]));
        if (filled[p] > filled[k]) ++w.river_ascending;
    }

    // ADR-021 phase 0: the basins the flood filled (measurement only).
    {
        const float kBasinMinDepth = 0.5f;
        std::vector<int> stack;
        std::vector<char> seen(N, 0);
        w.basins.clear();
        for (int k0 = 0; k0 < N; ++k0) {
            if (seen[k0] || !inside[k0] || h[k0] <= 0.0f || filled[k0] - h[k0] <= kBasinMinDepth) continue;
            SeedWorld::Basin b = {0, 0.0f, filled[k0], 0.0f, 0.0f};
            stack.clear();
            stack.push_back(k0);
            seen[k0] = 1;
            while (!stack.empty()) {
                const int k = stack.back();
                stack.pop_back();
                ++b.cells;
                b.depth = std::max(b.depth, filled[k] - h[k]);
                b.cx += -R + ((k % G) + 0.5f) * step;
                b.cz += -R + ((k / G) + 0.5f) * step;
                for (int d = 0; d < 4; ++d) {
                    const int ni = (k % G) + dxs[d], nj = (k / G) + dzs[d];
                    if (ni < 0 || ni >= G || nj < 0 || nj >= G) continue;
                    const int nk = nj * G + ni;
                    if (seen[nk] || !inside[nk] || h[nk] <= 0.0f || filled[nk] - h[nk] <= kBasinMinDepth) continue;
                    seen[nk] = 1;
                    stack.push_back(nk);
                }
            }
            b.cx /= b.cells;
            b.cz /= b.cells;
            w.basins.push_back(b);
        }
    }

    // Every river head followed to its outlet, as the harness asserts.
    for (int k = 0; k < N; ++k) {
        if (!inside[k] || h[k] <= 0.0f || acc[k] < wp.river_threshold) continue;
        bool head = true;
        for (int d = 0; d < 8 && head; ++d) {
            const int ni = (k % G) + dxs[d], nj = (k / G) + dzs[d];
            if (ni < 0 || ni >= G || nj < 0 || nj >= G) continue;
            const int nk = nj * G + ni;
            if (parent[nk] == k && acc[nk] >= wp.river_threshold) head = false;
        }
        if (!head) continue;
        ++w.river_paths_total;
        int cur = k, steps = 0;
        while (cur >= 0 && steps < 4 * N) {
            if (h[cur] <= 0.0f || !inside[cur]) { ++w.river_paths_to_ocean; break; }
            cur = parent[cur];
            ++steps;
        }
    }

    // Bin the segments so the carve only tests the few that could be near.
    w.rgrid_n = std::max(8, G / 4);
    w.rgrid_cell = 2.0f * R / w.rgrid_n;
    w.rgrid.assign(static_cast<size_t>(w.rgrid_n) * w.rgrid_n, std::vector<int>());
    for (size_t s = 0; s < w.rivers.size(); ++s) {
        const SeedWorld::RiverSeg& seg = w.rivers[s];
        const float pad = seg.width;
        const int i0 = std::max(0, static_cast<int>((std::min(seg.ax, seg.bx) - pad + R) / w.rgrid_cell));
        const int i1 = std::min(w.rgrid_n - 1, static_cast<int>((std::max(seg.ax, seg.bx) + pad + R) / w.rgrid_cell));
        const int j0 = std::max(0, static_cast<int>((std::min(seg.az, seg.bz) - pad + R) / w.rgrid_cell));
        const int j1 = std::min(w.rgrid_n - 1, static_cast<int>((std::max(seg.az, seg.bz) + pad + R) / w.rgrid_cell));
        for (int j = j0; j <= j1; ++j) {
            for (int i = i0; i <= i1; ++i) {
                w.rgrid[static_cast<size_t>(j) * w.rgrid_n + i].push_back(static_cast<int>(s));
            }
        }
    }
}

// --- layer 7: trace the way in ---------------------------------------------
//
// A candidate mouth is a point on land. The walk descends from it, asking the
// finished layer-6 density at every step whether it has broken into air yet.
// If it has, the polyline is kept; if it runs out of steps, the candidate is
// thrown away. Nothing is stored that did not reach a cave, which is where the
// connectivity guarantee comes from -- the same shape of argument as priority
// flood making rivers reach the sea, rather than tracing something plausible
// and asserting afterwards that it worked.

// A heading in the XZ plane, uniform in angle, without trig. Rejection
// sampling normalised with sqrt: cos/sin here would move the stored vertices
// by an ULP, and invariant 9 exists because exactly that moved a river.
static bool unit_heading(Rng& rng, float& hx, float& hz) {
    for (int t = 0; t < 24; ++t) {
        const float ax = rng.uniform() * 2.0f - 1.0f;
        const float az = rng.uniform() * 2.0f - 1.0f;
        const float d2 = ax * ax + az * az;
        if (d2 > 1.0e-8f && d2 <= 1.0f) {
            const float inv = 1.0f / std::sqrt(d2);
            hx = ax * inv;
            hz = az * inv;
            return true;
        }
    }
    return false;
}

// Descend from a point, wandering, until the rock opens. tilt is lateral
// metres per metre of drop, so 0 is a plumb shaft and 1 is a 45-degree ramp.
static bool walk_shaft(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                       Rng& rng, float sx, float sy, float sz, float surf,
                       int max_steps, float tilt,
                       std::vector<float>& px, std::vector<float>& py, std::vector<float>& pz) {
    float hx = 0.0f, hz = 0.0f;
    if (!unit_heading(rng, hx, hz)) return false;

    float cx = sx, cy = sy, cz = sz;
    px.clear(); py.clear(); pz.clear();
    px.push_back(cx); py.push_back(cy); pz.push_back(cz);

    for (int st = 0; st < max_steps; ++st) {
        // Wander the heading and renormalise. A straight shaft reads as a
        // mineshaft; nudging the vector and dividing by its length keeps the
        // wander trig-free.
        hx += (rng.uniform() * 2.0f - 1.0f) * 0.45f;
        hz += (rng.uniform() * 2.0f - 1.0f) * 0.45f;
        const float hd = hx * hx + hz * hz;
        if (hd > 1.0e-8f) {
            const float hinv = 1.0f / std::sqrt(hd);
            hx *= hinv;
            hz *= hinv;
        }
        const float ex = hx * tilt, ey = -1.0f, ez = hz * tilt;
        const float el = std::sqrt(ex * ex + ey * ey + ez * ez);
        const float k = wp.entrance_step / el;
        cx += ex * k;
        cy += ey * k;
        cz += ez * k;
        px.push_back(cx); py.push_back(cy); pz.push_back(cz);

        // Air within entrance_min_depth of the surface is an overhang, not a
        // cave. Without this the walk terminates one step in, under the lip it
        // started on, and the shaft connects the surface to itself.
        if (surf - cy < wp.entrance_min_depth) continue;
        if (terrain_density(w, wp, table, cx, cy, cz) <= 0.0f) return true;
    }
    return false;
}

// Turn a polyline into segments carrying the radius profile.
static void emit_shaft(std::vector<SeedWorld::EntranceSeg>& out, const WorldParams& wp,
                       const std::vector<float>& px, const std::vector<float>& py,
                       const std::vector<float>& pz, float mouth) {
    const int n = static_cast<int>(px.size());
    if (n < 2) return;
    const float inv = 1.0f / static_cast<float>(n - 1);
    for (int i = 0; i + 1 < n; ++i) {
        SeedWorld::EntranceSeg e;
        e.ax = px[i];     e.ay = py[i];     e.az = pz[i];
        e.bx = px[i + 1]; e.by = py[i + 1]; e.bz = pz[i + 1];
        e.ra = entrance_radius(static_cast<float>(i) * inv, mouth,
                               wp.entrance_throat, wp.entrance_bowl, wp.entrance_bowls);
        e.rb = entrance_radius(static_cast<float>(i + 1) * inv, mouth,
                               wp.entrance_throat, wp.entrance_bowl, wp.entrance_bowls);
        out.push_back(e);
    }
}

bool caves_enabled(const ArchetypeTable& table) {
    for (size_t i = 0; i < table.size(); ++i) {
        if (table[i].cave_density > 0.0f) return true;
    }
    return false;
}

static void bin_entrances(SeedWorld& w, const WorldParams& wp, int n);

void build_entrances(SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table) {
    // No caves, no shafts. The bin grid stays empty (egrid_n 0), which both
    // nearest_entrance and the engine's real_nearest_entrance read as "none".
    if (!caves_enabled(table)) return;
    const float R = wp.radius;
    Rng rng(w.s_entrance);

    // Accumulated locally and installed at the end. Appending to w.entrances as
    // we go would let one shaft's walk terminate in a previous shaft's air,
    // which is the same feedback trap terrain_base exists to avoid in layer 5.
    std::vector<SeedWorld::EntranceSeg> segs;
    std::vector<SeedWorld::EntranceMouth> mouths;
    std::vector<float> px, py, pz;
    int found = 0, tries = 0;

    while (found < wp.entrance_target && tries < wp.entrance_tries) {
        ++tries;

        // A mouth somewhere on land. Rejection inside the unit disc is already
        // uniform in AREA, which is the distribution wanted here; sampling a
        // radius uniformly would crowd every entrance into the middle.
        float ux = 0.0f, uz = 0.0f, ud = 0.0f;
        bool ok = false;
        for (int t = 0; t < 24 && !ok; ++t) {
            ux = rng.uniform() * 2.0f - 1.0f;
            uz = rng.uniform() * 2.0f - 1.0f;
            ud = ux * ux + uz * uz;
            ok = (ud > 1.0e-8f) && (ud <= 0.92f * 0.92f);   // clear of the edge taper
        }
        if (!ok) continue;

        const float mx = ux * R, mz = uz * R;
        const float rr = std::sqrt(ud);
        const float surf = terrain_height(w, wp, table, mx, mz, rr);
        if (surf <= wp.sea_level + 6.0f) continue;

        // Lateral metres per metre of drop. The range is wide on purpose:
        // at 0.3 the shaft is a pit you fall into, at 1.8 it is a ramp you can
        // walk down. A narrow range gives every entrance in the world the same
        // gradient, which reads as a template.
        const float tilt = 0.30f + 1.50f * rng.uniform();
        // Start above ground so the bowl actually breaks the surface.
        if (!walk_shaft(w, wp, table, rng, mx, surf + 1.5f, mz, surf,
                        wp.entrance_max_steps, tilt, px, py, pz)) {
            continue;
        }
        ++found;
        SeedWorld::EntranceMouth em;
        em.x = mx; em.y = surf; em.z = mz;
        em.reach = surf - py.back();
        em.seg_begin = static_cast<int>(segs.size());
        emit_shaft(segs, wp, px, py, pz, wp.entrance_mouth);
        em.seg_count = static_cast<int>(segs.size()) - em.seg_begin;
        mouths.push_back(em);

        // One dead-end side passage, sometimes. It is not required to reach
        // anything: a passage that goes nowhere is a feature, and the
        // connectivity guarantee is carried by the trunk.
        if (rng.uniform() < wp.entrance_branch_p && px.size() >= 6) {
            const size_t third = px.size() / 3;
            const size_t at = third + static_cast<size_t>(rng.next()) % third;
            std::vector<float> bx, by, bz;
            walk_shaft(w, wp, table, rng, px[at], py[at], pz[at], surf,
                       wp.entrance_max_steps / 3, 1.1f + rng.uniform(), bx, by, bz);
            if (bx.size() >= 2) emit_shaft(segs, wp, bx, by, bz, wp.entrance_throat);
        }
    }

    w.entrances.swap(segs);
    w.entrance_mouths.swap(mouths);
    w.entrance_count = found;
    w.entrance_tries_used = tries;

    bin_entrances(w, wp, 128);
}

// Bin in XZ, padded by the widest radius the segment reaches (and the wall
// noise) so the 3x3 lookup cannot miss a chamber that bulges across a cell
// line.
static void bin_entrances(SeedWorld& w, const WorldParams& wp, int n) {
    const float R = wp.radius;
    w.egrid_n = n;
    w.egrid_cell = 2.0f * R / w.egrid_n;
    w.egrid.assign(static_cast<size_t>(w.egrid_n) * w.egrid_n, std::vector<int>());
    for (size_t sg = 0; sg < w.entrances.size(); ++sg) {
        const SeedWorld::EntranceSeg& e = w.entrances[sg];
        const float pad = std::max(e.ra, e.rb) + wp.entrance_falloff + w.cave_wall_amp;
        const int i0 = std::max(0, static_cast<int>((std::min(e.ax, e.bx) - pad + R) / w.egrid_cell));
        const int i1 = std::min(w.egrid_n - 1, static_cast<int>((std::max(e.ax, e.bx) + pad + R) / w.egrid_cell));
        const int j0 = std::max(0, static_cast<int>((std::min(e.az, e.bz) - pad + R) / w.egrid_cell));
        const int j1 = std::min(w.egrid_n - 1, static_cast<int>((std::max(e.az, e.bz) + pad + R) / w.egrid_cell));
        for (int j = j0; j <= j1; ++j) {
            for (int i = i0; i <= i1; ++i) {
                w.egrid[static_cast<size_t>(j) * w.egrid_n + i].push_back(static_cast<int>(sg));
            }
        }
    }
}

// --- layer 7 since v19: placed caves --------------------------------------
// docs/worldgen-design.md, "Layer 7 -- placed caves". Each biome with
// caves.per_km2 > 0 has its own jittered candidate grid of 1 km /
// sqrt(per_km2) cells. A cell whose spot passes holds one cave, a pure
// function of (biome, i, j): the spot, the heading, every length and radius.
// A spot that fails (sea, river, steep, another biome, too little rock over
// the path) is retried at up to `tries` other spots in the same cell, which
// is what turns a density into a guarantee. The shape is capsules -- a bowl
// at the mouth, a descending tunnel that wanders, chambers of overlapping
// horizontal capsules -- carried in the entrance buffers the shafts used, so
// the carve, the GPU path and the hash are layer 7's own.
//
// Invariant 9 throughout: directions by rejection sampling normalised with
// sqrt, no trigonometry.

static inline float lerp_range(const float* r, float u) { return r[0] + (r[1] - r[0]) * u; }

static void push_seg(std::vector<SeedWorld::EntranceSeg>& out, float ax, float ay, float az, float ra,
                     float bx, float by, float bz, float rb) {
    SeedWorld::EntranceSeg e;
    e.ax = ax; e.ay = ay; e.az = az; e.ra = ra;
    e.bx = bx; e.by = by; e.bz = bz; e.rb = rb;
    out.push_back(e);
}

static void wander(Rng& rng, float turn, float& hx, float& hz) {
    hx += (rng.uniform() * 2.0f - 1.0f) * turn;
    hz += (rng.uniform() * 2.0f - 1.0f) * turn;
    const float hd = hx * hx + hz * hz;
    if (hd > 1.0e-8f) {
        const float hinv = 1.0f / std::sqrt(hd);
        hx *= hinv;
        hz *= hinv;
    }
}

// Builds one cave at (x, z) of biome a, or returns false if the rock over it
// is too thin anywhere past the mouth. rng carries the shape's rolls.
static bool shape_cave(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                       const BiomeArchetype& a, Rng& rng, float x, float z, float surf,
                       bool sealed, SeedWorld::Cave& cave,
                       std::vector<SeedWorld::EntranceSeg>& segs) {
    const CaveTable& ct = table.caves;
    const float R = wp.radius;
    auto height_at = [&](float px, float pz) {
        return terrain_height(w, wp, table, px, pz, std::sqrt(px * px + pz * pz) / R);
    };
    // A path point is only kept with `cover` metres of rock over its top --
    // over the carve's real reach, which is the radius plus the feathering
    // outside the wall and the wall noise. Measured from the radius alone a
    // 3 m cover left 0.7 m of rock, which the near field's 1 m grid reads as
    // open: the shallow stretch behind a mouth glowed with leaked daylight.
    // Plus the overhang term's reach where the point is: layer 6 can drop the
    // real surface up to strength x overhang_scale under the 2.5D height this
    // measures from (3 m in forest), and a roof that thin let daylight
    // through the near field's 1 m grid -- a lit stretch 70 m into a tunnel.
    const float reach = wp.entrance_falloff + ct.wall_noise;
    auto covered = [&](float px, float py, float pz, float r) {
        int bio[8];
        float bw[8];
        const int nb = biome_mix(w, wp, px, pz, bio, bw);
        float ov = 0.0f;
        for (int k = 0; k < nb; ++k) ov = ov + bw[k] * table[bio[k]].overhang_strength;
        return height_at(px, pz) - (py + r + reach + ov * wp.overhang_scale) >= ct.cover;
    };

    float hx = 0.0f, hz = 0.0f;
    if (!unit_heading(rng, hx, hz)) return false;
    const float rm  = lerp_range(a.cave_mouth, rng.uniform());
    const float rt  = lerp_range(a.cave_radius, rng.uniform());
    const float len = lerp_range(a.cave_tunnel, rng.uniform());
    const float dep = lerp_range(a.cave_depth, rng.uniform());
    const float floor_y = surf - dep;
    segs.clear();
    cave.hx = hx;
    cave.hz = hz;

    float ex = x, ey = floor_y + rt, ez = z;   // the tunnel's end so far
    float er = rt;
    float path = 0.0f;
    if (!sealed) {
        // The mouth: a bowl centred a little above the ground, sloping into
        // the ground along the heading -- wide enough to be seen from a
        // distance, and a ramp, not a pit.
        const float m0x = x - hx * 0.3f * rm, m0y = surf + 0.25f * rm, m0z = z - hz * 0.3f * rm;
        const float m1x = x + hx * 0.9f * rm, m1y = surf - 0.8f * rm, m1z = z + hz * 0.9f * rm;
        const float rmid = 0.5f * (rm + rt);
        push_seg(segs, m0x, m0y, m0z, rm, m1x, m1y, m1z, rmid);
        // The throat, down to tunnel size.
        const float tx = m1x + hx * rm, ty = m1y - 0.4f * rm, tz = m1z + hz * rm;
        push_seg(segs, m1x, m1y, m1z, rmid, tx, ty, tz, rt);
        ex = tx; ey = ty; ez = tz;

        // The tunnel: centre line from the throat down to a radius over the
        // chamber floor, in `segment` steps, never steeper than max_grade.
        const float end_y = floor_y + rt;
        const float drop = ey - end_y;
        int n = static_cast<int>(std::ceil(len / ct.segment));
        const int n_grade = static_cast<int>(std::ceil(drop / (ct.max_grade * ct.segment)));
        if (n_grade > n) n = n_grade;
        if (n < 1) n = 1;
        const float dy = drop / static_cast<float>(n);
        const float steepest = ct.max_grade * ct.segment * 0.85f;   // drop per segment at the walkable grade
        for (int k = 0; k < n; ++k) {
            // Up to six headings for this segment: one that would run out of
            // the rock (a slope falling away, a coast) is tried again turned,
            // so a tunnel bends round the hill instead of the spot failing.
            // Every try draws from rng, so the cave stays a pure function of
            // its cell.
            bool placed = false;
            float nx = ex, ny = ey, nz = ez, nr = rt;
            const float base_hx = hx, base_hz = hz;
            for (int attempt = 0; attempt < 6 && !placed; ++attempt) {
                hx = base_hx; hz = base_hz;
                wander(rng, a.cave_turn * (1.0f + static_cast<float>(attempt)), hx, hz);
                nr = rt * (0.85f + 0.3f * rng.uniform());
                // The even descent first; from the fourth try, as steep as can
                // be walked -- under a rising hill or a thin edge, going down
                // finds rock where turning does not. Never below the floor.
                float dyk = attempt < 3 ? dy : steepest;
                if (dyk > ey - end_y) dyk = ey - end_y;
                if (dyk < 0.0f) dyk = 0.0f;
                float run = ct.segment * ct.segment - dyk * dyk;
                run = run > 0.25f ? std::sqrt(run) : 0.5f;
                nx = ex + hx * run; ny = ey - dyk; nz = ez + hz * run;
                placed = true;
                // Every 2 m, not only at the vertices: a tunnel heading for
                // the coast ran out under the seabed between two 8 m
                // vertices, and the sunlit sea floor glowed at the end of it.
                if (path + ct.segment > 2.0f * rm) {
                    for (int q = 1; q <= 4 && placed; ++q) {
                        const float u = 0.25f * static_cast<float>(q);
                        if (!covered(ex + (nx - ex) * u, ey + (ny - ey) * u, ez + (nz - ez) * u,
                                     er + (nr - er) * u)) placed = false;
                    }
                }
            }
            if (!placed) return false;
            path += ct.segment;
            push_seg(segs, ex, ey, ez, er, nx, ny, nz, nr);
            ex = nx; ey = ny; ez = nz; er = nr;
        }
    }

    // The chambers: a main horizontal capsule along the heading, a second
    // across it off centre, and a raised dome over the middle. Overlapping
    // radii give an irregular room with a rounded floor; its height is the
    // capsules' diameter, so a wide room stays a cavern, not a ball.
    float cfloor = ey - er;
    for (int c = 0; c < a.cave_chambers; ++c) {
        const float wdt = lerp_range(a.cave_chamber, rng.uniform());
        const float hgt = lerp_range(a.cave_chamber_h, rng.uniform());
        const float rc = 0.5f * hgt;
        const float rdome = rc * 1.2f;
        const float dy_dome = 0.35f * rc;
        const float top = rdome + dy_dome;   // the room's top over its axis
        float span = wdt - 2.0f * rc;
        if (span < 0.0f) span = 0.0f;
        const float along_u = rng.uniform(), half_u = rng.uniform();
        float half = 0.5f * wdt * (0.5f + 0.5f * half_u) - rc;
        if (half < 0.0f) half = 0.0f;
        const float qx = -hz, qz = hx;   // across
        // Rock over the whole room: a 5 x 5 grid over its footprint (the main
        // capsule's length by the cross capsule's), each point with the
        // room's full height under it. A room short of rock is not given up
        // at once: the tunnel goes on one more segment down and the room
        // is tried there, up to three times and 10 m past the deepest the
        // biome asks for -- a big cavern under rolling ground needs the
        // depth, and failing the spot cost forest a fifth of its caves.
        auto room_fits = [&](float rx, float rz, float rcy) {
            const float rmx = rx + hx * (0.5f * rc + 0.5f * span), rmz = rz + hz * (0.5f * rc + 0.5f * span);
            const float ext = 0.5f * span + rc, wide = half + 0.85f * rc;
            for (int gu = -2; gu <= 2; ++gu) {
                for (int gv = -2; gv <= 2; ++gv) {
                    const float fa = 0.5f * ext * static_cast<float>(gu);
                    const float fb = 0.5f * wide * static_cast<float>(gv);
                    if (!covered(rmx + hx * fa + qx * fb, rcy, rmz + hz * fa + qz * fb, top)) return false;
                }
            }
            return true;
        };
        int deeper = 0;
        while (!room_fits(ex, ez, cfloor + rc)) {
            const float drop = ct.max_grade * ct.segment * 0.85f;
            if (deeper >= 5 || surf - (cfloor - drop) > a.cave_depth[1] + 10.0f) return false;
            float run2 = ct.segment * ct.segment - drop * drop;
            run2 = run2 > 0.25f ? std::sqrt(run2) : 0.5f;
            const float nx = ex + hx * run2, ny = ey - drop, nz = ez + hz * run2;
            for (int q = 1; q <= 4; ++q) {
                const float u = 0.25f * static_cast<float>(q);
                if (!covered(ex + (nx - ex) * u, ey + (ny - ey) * u, ez + (nz - ez) * u, er)) return false;
            }
            push_seg(segs, ex, ey, ez, er, nx, ny, nz, er);
            ex = nx; ey = ny; ez = nz;
            cfloor = ey - er;
            path += ct.segment;
            ++deeper;
        }
        const float cy = cfloor + rc;
        const float p0x = ex + hx * 0.5f * rc, p0z = ez + hz * 0.5f * rc;
        const float p1x = p0x + hx * span, p1z = p0z + hz * span;
        const float mx = 0.5f * (p0x + p1x), mz = 0.5f * (p0z + p1z);
        const float along = (along_u - 0.5f) * 0.5f * span;
        const float cxm = mx + hx * along, czm = mz + hz * along;
        // The tunnel drops into the room: join its end to the main capsule.
        if (!sealed || c > 0) push_seg(segs, ex, ey, ez, er, p0x, cy, p0z, rc);
        push_seg(segs, p0x, cy, p0z, rc, p1x, cy, p1z, rc);
        push_seg(segs, cxm + qx * half, cy, czm + qz * half, 0.85f * rc,
                 cxm - qx * half, cy, czm - qz * half, 0.85f * rc);
        push_seg(segs, mx, cy + dy_dome, mz, rdome, mx, cy + dy_dome, mz, rdome);
        cave.cx = mx; cave.cy = cy; cave.cz = mz;
        cave.floor_y = cfloor;

        // A further chamber: a short passage on from the far end.
        if (c + 1 < a.cave_chambers) {
            wander(rng, a.cave_turn, hx, hz);
            const float sx = p1x, sz = p1z, sy = cfloor + rt;
            const float nx = sx + hx * 3.0f * ct.segment, nz = sz + hz * 3.0f * ct.segment;
            const float ny = sy - 0.3f * 3.0f * ct.segment;
            if (!covered(nx, ny, nz, rt)) return false;
            push_seg(segs, sx, sy, sz, rt, nx, ny, nz, rt);
            ex = nx; ey = ny; ez = nz; er = rt;
            cfloor = ny - rt;
            path += 3.0f * ct.segment;
        }
    }
    cave.length = path;
    return true;
}

void build_caves(SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table) {
    w.entrances.clear();
    w.entrance_mouths.clear();
    w.caves.clear();
    w.entrance_count = 0;
    w.cave_cells.assign(table.size(), 0);
    w.cave_filled.assign(table.size(), 0);
    w.cave_unfilled.assign(table.size(), 0);
    bool any = false;
    for (size_t b = 0; b < table.size(); ++b) if (table[b].cave_per_km2 > 0.0f) any = true;
    if (!any || !table.caves.present) return;

    const CaveTable& ct = table.caves;
    const float R = wp.radius;
    const float sea = table.sea_level;
    w.cave_wall_amp = ct.wall_noise;
    w.cave_wall_freq = 1.0f / ct.wall_period;

    auto height_at = [&](float px, float pz) {
        return terrain_height(w, wp, table, px, pz, std::sqrt(px * px + pz * pz) / R);
    };
    auto dominant = [&](float px, float pz, float& weight) {
        int bio[8];
        float bw[8];
        const int nb = biome_mix(w, wp, px, pz, bio, bw);
        int best = -1;
        weight = 0.0f;
        for (int k = 0; k < nb; ++k) {
            if (bw[k] > weight) { weight = bw[k]; best = bio[k]; }
        }
        return best;
    };

    std::vector<SeedWorld::EntranceSeg> segs;
    for (size_t bi = 0; bi < table.size(); ++bi) {
        const BiomeArchetype& a = table[bi];
        if (a.cave_per_km2 <= 0.0f) continue;
        const int b = static_cast<int>(bi);
        const float cell = 1000.0f / std::sqrt(a.cave_per_km2);
        // Each biome its own grid and its own seed: retuning one never moves
        // another's caves (invariant 4's reasoning, inside a layer).
        const uint32_t seed = w.s_caves ^ (0x9E3779B9u * static_cast<uint32_t>(b + 1));
        const int n = static_cast<int>(std::ceil(R / cell));
        for (int j = -n; j < n; ++j) {
            for (int i = -n; i < n; ++i) {
                // The cell counts towards the biome's guarantee if its centre
                // stands on the biome's dry land -- and ADR-015's ring is not
                // that. Its crest is high and dry and the dominant biome
                // there is whatever the cell weights say, so a ring cell
                // counted towards the guarantee and could never meet it:
                // every spot it tries is inside the ring, which cave mouths
                // keep off. Measured, that alone took forest from 1.80 to
                // 1.57 per km2 against a 2.0 target. It changes only this
                // COUNT, never which caves are placed.
                const float ccx = (static_cast<float>(i) + 0.5f) * cell;
                const float ccz = (static_cast<float>(j) + 0.5f) * cell;
                bool candidate = false;
                if (ccx * ccx + ccz * ccz <= 0.81f * R * R) {
                    float wt = 0.0f;
                    if (dominant(ccx, ccz, wt) == b && height_at(ccx, ccz) > sea + ct.shore &&
                        !ground_claimed(w, table, ccx, ccz, 0.0f))
                        candidate = true;
                }
                if (candidate) ++w.cave_cells[bi];

                int why[7] = {0, 0, 0, 0, 0, 0, 0};
                bool got = false, owed = false;
                float u0x = 0.5f, u0z = 0.5f;   // the first spot, in cell units
                for (int t = 0; t < ct.tries; ++t) {
                    // Inside the middle 80% of the cell, so neighbours keep
                    // at least a fifth of a cell apart.
                    // Every other retry stays within 0.15 cell of the first
                    // spot, which is known to be the biome's dry land: a cell
                    // owed for a thin coastal or border strip of the biome
                    // otherwise spent its tries in the sea and the next biome.
                    // The 80% jitter still bounds it, so neighbours keep apart.
                    const uint32_t k0 = static_cast<uint32_t>(t) * 4u;
                    float ux = tree_unit(tree_hash(i, j, seed, k0));
                    float uz = tree_unit(tree_hash(i, j, seed, k0 + 1u));
                    if (t > 0 && (t & 1) == 1) {
                        ux = u0x + (ux - 0.5f) * 0.375f;
                        uz = u0z + (uz - 0.5f) * 0.375f;
                        ux = ux < 0.0f ? 0.0f : (ux > 1.0f ? 1.0f : ux);
                        uz = uz < 0.0f ? 0.0f : (uz > 1.0f ? 1.0f : uz);
                    }
                    if (t == 0) { u0x = ux; u0z = uz; }
                    const float x = (static_cast<float>(i) + 0.1f + 0.8f * ux) * cell;
                    const float z = (static_cast<float>(j) + 0.1f + 0.8f * uz) * cell;
                    // The first spot decides whether the cell owes this
                    // biome a cave at all: a uniform point of the cell lands
                    // on its dry land with the chance that is its share of
                    // the cell, so the density comes out at per_km2 over the
                    // biome's land. The retries after it only find a spot
                    // that works. (Letting any of them qualify the cell gave
                    // meadows, patchy at this scale, 2.5 a km2 for 1.)
                    if (x * x + z * z > 0.81f * R * R) { ++why[0]; if (t == 0) break; continue; }
                    float wt = 0.0f;
                    const int dom = dominant(x, z, wt);
                    if (t == 0 && dom != b) { ++why[1]; break; }
                    if (dom != b) { ++why[1]; continue; }
                    const float surf = height_at(x, z);
                    if (surf < sea + ct.shore) { ++why[2]; if (t == 0) break; continue; }
                    owed = true;
                    // Gentle enough at the mouth: the grade over 6 m each way.
                    const float sx = (height_at(x + 6.0f, z) - height_at(x - 6.0f, z)) / 12.0f;
                    const float sz = (height_at(x, z + 6.0f) - height_at(x, z - 6.0f)) / 12.0f;
                    if (sx * sx + sz * sz > ct.max_slope * ct.max_slope) { ++why[3]; continue; }
                    // No river clearance since v48: layer 5's channels are dry
                    // valleys (see tree_at_cell). why[4] is no longer counted.
                    if (ground_claimed(w, table, x, z, a.cave_mouth[1] + 5.0f)) { ++why[5]; continue; }

                    Rng rng(static_cast<uint64_t>(tree_hash(i, j, seed, k0 + 2u)) |
                            (static_cast<uint64_t>(tree_hash(i, j, seed, k0 + 3u)) << 32));
                    const bool sealed = rng.uniform() < a.cave_sealed;
                    SeedWorld::Cave cave = {};
                    if (!shape_cave(w, wp, table, a, rng, x, z, surf, sealed, cave, segs)) { ++why[6]; continue; }

                    cave.id = cave_id(b, i, j);
                    cave.biome = b;
                    cave.x = x; cave.y = surf; cave.z = z;
                    cave.sealed = sealed;
                    cave.seg_begin = static_cast<int>(w.entrances.size());
                    cave.seg_count = static_cast<int>(segs.size());
                    w.entrances.insert(w.entrances.end(), segs.begin(), segs.end());
                    w.caves.push_back(cave);
                    if (!sealed) {
                        SeedWorld::EntranceMouth em;
                        em.x = x; em.y = surf; em.z = z;
                        em.reach = surf - cave.floor_y;
                        em.seg_begin = cave.seg_begin;
                        em.seg_count = cave.seg_count;
                        w.entrance_mouths.push_back(em);
                    }
                    if (candidate) ++w.cave_filled[bi];
                    got = true;
                    break;
                }
                if (owed && !got) {
                    for (int k = 0; k < 7; ++k) w.cave_reject[k] += why[k];
                    ++w.cave_unfilled[bi];
                }
            }
        }
    }
    w.entrance_count = static_cast<int>(w.entrance_mouths.size());
    // 78 m bins: a forest cave runs to ~30 capsules, and the 3x3 lookup reads
    // only those near a sample rather than every cave within 470 m.
    bin_entrances(w, wp, 256);
}

float cave_bottom_in_box(const SeedWorld& w, float x0, float z0, float x1, float z1, float pad) {
    float best = 3.4e38f;
    if (w.egrid_n <= 0 || w.entrances.empty()) return best;
    const float R = 0.5f * w.egrid_cell * static_cast<float>(w.egrid_n);
    const int N = w.egrid_n;
    const int i0 = std::max(0, static_cast<int>((x0 + R) / w.egrid_cell));
    const int i1 = std::min(N - 1, static_cast<int>((x1 + R) / w.egrid_cell));
    const int j0 = std::max(0, static_cast<int>((z0 + R) / w.egrid_cell));
    const int j1 = std::min(N - 1, static_cast<int>((z1 + R) / w.egrid_cell));
    for (int j = j0; j <= j1; ++j) {
        for (int i = i0; i <= i1; ++i) {
            const std::vector<int>& bin = w.egrid[static_cast<size_t>(j) * N + i];
            for (size_t m = 0; m < bin.size(); ++m) {
                const SeedWorld::EntranceSeg& e = w.entrances[bin[m]];
                const float r = std::max(e.ra, e.rb) + w.cave_wall_amp + 1.5f + pad;   // + entrance_falloff
                if (std::max(e.ax, e.bx) + r < x0 || std::min(e.ax, e.bx) - r > x1) continue;
                if (std::max(e.az, e.bz) + r < z0 || std::min(e.az, e.bz) - r > z1) continue;
                const float lo = std::min(e.ay, e.by) - r;
                if (lo < best) best = lo;
            }
        }
    }
    return best;
}

SeedWorld build_world(uint64_t world_seed,
                             const WorldParams& wp,
                             const ArchetypeTable& table,
                             const AssignParams& ap) {
    SeedWorld w;

    w.s_cont = feature_seed(world_seed, FEATURE_CONTINENT);
    w.s_dang = feature_seed(world_seed, FEATURE_DANGER);
    w.s_wx   = feature_seed(world_seed, FEATURE_WARP_X);
    w.s_wz   = feature_seed(world_seed, FEATURE_WARP_Z);
    w.s_height = feature_seed(world_seed, FEATURE_HEIGHT);
    w.s_overhang = feature_seed(world_seed, FEATURE_OVERHANG);
    w.s_cave = feature_seed(world_seed, FEATURE_CAVE);
    w.s_entrance = feature_seed(world_seed, FEATURE_ENTRANCE);
    w.s_caves    = feature_seed(world_seed, FEATURE_CAVES);
    w.s_trees = feature_seed(world_seed, FEATURE_TREES);
    w.s_tree_patch = feature_seed(world_seed, FEATURE_TREE_PATCH);
    w.s_rocks = feature_seed(world_seed, FEATURE_ROCKS);
    w.s_rock_patch = feature_seed(world_seed, FEATURE_ROCK_PATCH);
    w.s_forage = feature_seed(world_seed, FEATURE_FORAGE);
    w.s_spawn  = feature_seed(world_seed, FEATURE_SPAWN);
    w.s_detail = feature_seed(world_seed, FEATURE_DETAIL);
    w.s_detail_fine = feature_seed(world_seed, FEATURE_DETAIL_FINE);
    w.s_flats = feature_seed(world_seed, FEATURE_FLATS);
    w.s_sites = feature_seed(world_seed, FEATURE_SITES);
    w.s_wall  = feature_seed(world_seed, FEATURE_WALL);
    w.wall_noise_on = wp.wall_noise;
    w.wall_face_on  = wp.wall_face;
    w.wall_talus_on = wp.wall_talus;
    const uint32_t s_dang = w.s_dang, s_wx = w.s_wx, s_wz = w.s_wz;

    // Layer 0 first: the knee moves the offset, and everything from the
    // raster (layers 2 and 3) down reads the result.
    w.l0 = make_layer0(wp, world_seed);
    if (wp.knee) {
        apply_land_knee(w.l0, wp, w.knee_raw_land, w.knee_land, w.knee_ms);
    }
    // ADR-021 decision 4 (revised): the massifs, on layer 0's land and
    // before the raster, which reads their lift into the cells.
    w.mountains = make_mountains(table, wp, w.l0, world_seed, w.boss_candidates, w.mountain_parents);
    // The boss candidates (the first of them) go into the MASK, so their land
    // is layer 0's: every reader of the continent sees it.
    w.mountains.boss = w.boss_candidates;
    w.mountains.scale = wp.continent_scale;
    w.l0.mt = w.mountains;
    if (w.boss_candidates > 0)
        w.true_summit = static_cast<int>(hash64(world_seed ^ static_cast<uint64_t>(FEATURE_TRUE_SUMMIT)) %
                                         static_cast<uint64_t>(w.boss_candidates));
    const uint32_t s_cell = feature_seed(world_seed, FEATURE_CELLS);

    w.pts = scatter_cells(wp, s_cell);
    const std::vector<std::pair<float, float> >& pts = w.pts;
    const int n = static_cast<int>(pts.size());
    if (n == 0) return w;

    const float R = wp.radius;
    w.lookup.build(pts, R);
    const CellLookup& lookup = w.lookup;
    auto nearest = [&](float x, float z) { return lookup.nearest(pts, x, z); };

    // Rasterise the disc: real cell areas, real land mask, real adjacency.
    const int   G = wp.grid;
    const float step = 2.0f * R / G;
    const float sample_area = step * step;

    std::vector<double> acc_x(n, 0.0), acc_z(n, 0.0);
    std::vector<double> acc_total(n, 0.0), acc_land(n, 0.0);
    // ADR-015 decision 3: the radial land histogram the wall's radius is
    // solved against. Filled here because the loop below already has every
    // sample's radius and whether it is land, so it costs one add a sample.
    w.land_bins.assign(SeedWorld::kWallBins, 0.0f);
    std::vector<char> adj(static_cast<size_t>(n) * n, 0);
    std::vector<int> row_prev(G, -1), row_cur(G, -1);

    // The land fraction is a share of the LAND's disc (ADR-021 phase 2), so
    // the same land reads the same fraction in a bigger sea: 29.4% stays
    // 29.4% when R grows past land_radius and nothing else moves.
    double disc_area = 0.0, land_area = 0.0, land_disc_area = 0.0;
    std::vector<double> acc_lift(n, 0.0);
    const float edge = land_edge(wp);

    for (int gj = 0; gj < G; ++gj) {
        const float z = -R + (gj + 0.5f) * step;
        for (int gi = 0; gi < G; ++gi) {
            const float x = -R + (gi + 0.5f) * step;
            const float rr = std::sqrt(x * x + z * z) / R;
            if (rr > 1.0f) { row_cur[gi] = -1; continue; }

            const float wx = x + wp.warp_amp * fbm(x * wp.warp_freq, z * wp.warp_freq, 2, 2.0f, 0.5f, s_wx);
            const float wz = z + wp.warp_amp * fbm(x * wp.warp_freq, z * wp.warp_freq, 2, 2.0f, 0.5f, s_wz);
            const int ci = nearest(wx, wz);
            row_cur[gi] = ci;
            if (ci < 0) continue;

            disc_area += sample_area;
            if (rr <= edge) land_disc_area += sample_area;
            acc_total[ci] += sample_area;
            acc_x[ci] += x;
            acc_z[ci] += z;

            const float h = layer0_height(x, z, rr, w.l0);
            if (rr > 0.95f && h > w.max_h_outer) w.max_h_outer = h;
            if (h > wp.sea_level) {
                acc_land[ci] += sample_area;
                land_area += sample_area;
                if (w.mountains.count > 0)
                    acc_lift[ci] += static_cast<double>(mountain_apply(0.0f, h, wp.sea_level, x, z, w.mountains, 0.0f) +
                                                        mountain_lift_span(x, z, w.mountains, 0.0f, 0, w.mountains.boss)) *
                                    sample_area;
                int wb = static_cast<int>(rr * static_cast<float>(SeedWorld::kWallBins));
                if (wb < 0) wb = 0;
                if (wb >= SeedWorld::kWallBins) wb = SeedWorld::kWallBins - 1;
                w.land_bins[static_cast<size_t>(wb)] += sample_area;
            }

            if (gi > 0 && row_cur[gi - 1] >= 0 && row_cur[gi - 1] != ci) {
                adj[static_cast<size_t>(ci) * n + row_cur[gi - 1]] = 1;
                adj[static_cast<size_t>(row_cur[gi - 1]) * n + ci] = 1;
            }
            if (row_prev[gi] >= 0 && row_prev[gi] != ci) {
                adj[static_cast<size_t>(ci) * n + row_prev[gi]] = 1;
                adj[static_cast<size_t>(row_prev[gi]) * n + ci] = 1;
            }
        }
        row_prev.swap(row_cur);
    }

    w.land_fraction = land_disc_area > 0.0 ? static_cast<float>(land_area / land_disc_area) : 0.0f;
    if (!wp.knee) { w.knee_raw_land = w.land_fraction; w.knee_land = w.land_fraction; }

    // Build cell records from the rasterised truth.
    w.cells.resize(n);
    std::vector<CellRecord>& cells = w.cells;
    for (int i = 0; i < n; ++i) {
        CellRecord& c = cells[i];
        c.total_area = static_cast<float>(acc_total[i]);
        c.land_area  = static_cast<float>(acc_land[i]);
        c.mountain_lift = acc_land[i] > 0.0 ? static_cast<float>(acc_lift[i] / acc_land[i]) : 0.0f;
        if (acc_total[i] > 0.0) {
            c.cx = static_cast<float>(acc_x[i] / (acc_total[i] / sample_area));
            c.cz = static_cast<float>(acc_z[i] / (acc_total[i] / sample_area));
        } else {
            c.cx = pts[i].first; c.cz = pts[i].second;
        }
        const float rr = std::sqrt(c.cx * c.cx + c.cz * c.cz) / R;
        c.norm_area = rr * rr;
        c.danger    = layer1_danger(c.cx, c.cz, rr, wp, s_dang);
        c.is_land   = c.total_area > 0.0f && c.land_area > wp.land_cell_share * c.total_area;
    }

    // ADR-015 decision 3: the wall's radius, after layer 0 and before layer 3,
    // because layer 3's tier filter is the first thing that reads it.
    if (table.wall.present) {
        double outside = 0.0;
        for (size_t b = 0; b < table.size(); ++b) {
            const BiomeArchetype& a = table[b];
            if (!a.has_quota() || a.tier <= 0 || a.tier > table.wall.outside_tier) continue;
            outside += static_cast<double>(a.area_fraction);
        }
        // area_fraction is a share of the QUOTA land -- what is left once the
        // geometric rows have taken theirs (decision 2) -- and the solve
        // below works in shares of ALL land. Without this the ring is sized
        // about 5% small, which is the whole of the tier-1 margin: measured,
        // forest came out 26% under its quota and rift 47% over, because
        // what tier 1 could not fit outside the ring fell through to
        // whichever row sorts last.
        double centre = 0.0;
        for (size_t b = 0; b < table.size(); ++b) {
            if (table[b].centre_radius <= 0.0f) continue;
            centre += 1.0 - static_cast<double>(wall_land_outside(
                w.land_bins.data(), SeedWorld::kWallBins, land_area, table[b].centre_radius));
        }
        if (centre > 0.5) centre = 0.5;
        w.wall_target = static_cast<float>(outside * (1.0 + static_cast<double>(table.wall.pocket)) *
                                           (1.0 - centre));
        w.r_wall = solve_wall_radius(w.land_bins.data(), SeedWorld::kWallBins, land_area, w.wall_target);
        w.r_wall_m = w.r_wall * R;
        w.wall_outside = wall_land_outside(w.land_bins.data(), SeedWorld::kWallBins, land_area, w.r_wall);
    }

    CellGraph& graph = w.graph;
    graph.offset.resize(n + 1, 0);
    for (int i = 0; i < n; ++i) {
        graph.offset[i] = static_cast<int>(graph.list.size());
        for (int j = 0; j < n; ++j) if (adj[static_cast<size_t>(i) * n + j]) graph.list.push_back(j);
    }
    graph.offset[n] = static_cast<int>(graph.list.size());

    // --- the thing under test ---
    // The wall is per SEED, so it is handed to layer 3 here rather than set
    // by the caller: a tuning knob and this seed's solved answer are
    // different things, and only one of them is the caller's to choose.
    AssignParams ap_seed = ap;
    ap_seed.r_wall = w.r_wall;
    ap_seed.outside_tier = table.wall.present ? table.wall.outside_tier : 0;
    ap_seed.inside_pull = table.wall.present ? table.wall.inside_pull : 0.0f;
    assign_biomes(cells, graph, table, ap_seed, w.biome, w.stats);

    // Layer 5 runs last: it needs the finished heightfield, which needs the
    // biome assignment.
    build_rivers(w, wp, table);

    // Layer 5b: level sites, clear of the channels just traced. The ring's
    // footprint is already known (r_wall_m), so a site keeps off it, but its
    // HEIGHT is not solved yet -- so the sites are placed on the world
    // without it, which is what they should be placed on.
    build_flats(w, wp, table);

    // ADR-015 decision 3: the crest, last of the things that read the ground
    // and first of the things the ground reads.
    solve_wall_crest(w, wp, table);

    // Layer 7 after that again: the descent walks against the finished
    // density, which needs the carved heightfield under it.
    if (wp.placed_caves) build_caves(w, wp, table);
    else build_entrances(w, wp, table);

    // ADR-015 decision 6, layer 11: last. A site keeps off the ring, the flat
    // sites, the channels and the caves, and every one of those is finished
    // by now -- so it is the site that gives way, which is the right way
    // round: the cave layer carries a density GUARANTEE and the sites do not.
    build_sites(w, wp, table, nullptr);

    // ADR-015 decision 6: the spawn, and then the site kinds ANCHORED to it.
    // This is the one place layer 11 runs in two halves, and why: decision 6
    // guarantees a satyr shrine within 1.5 km of the spawn, and a shrine
    // placed from the spawn is on the spawn's own landmass by construction
    // where a shrine merely scattered is not (measured: the criterion read
    // 105 of 200 seeds against a 95% bar).
    //
    // Caching the spawn here is not an optimisation. An anchored stamp moves
    // the ground, so find_spawn asked again after the world is built would
    // search a different world; one world has one spawn.
    w.spawn = find_spawn(w, wp, table);
    w.spawn_valid = true;
    build_sites(w, wp, table, &w.spawn);
    return w;
}

// --- layer 5b: flat sites -----------------------------------------------------
// One candidate per cell, a pure function of the cell like a tree: jitter,
// keep roll, radius. Kept only where the land is already gentle -- the pad
// levels the last metre or two, it does not cut a terrace into a hillside --
// dry, and clear of every channel. The level is the mean of the pad's own
// heights, so cut and fill balance.
// The steepest rise over run a flat site's eased shoulder may have, under
// validate's 0.6 (~31 degrees) with room for the field's own wobble.
static const float kFlatShoulderMax = 0.55f;

void build_flats(SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table) {
    w.flats.clear();
    w.fgrid.clear();
    const FlatTable& ft = table.flats;
    if (!ft.present || w.rgrid_n <= 0) return;
    bool any = false;
    for (size_t b = 0; b < table.size(); ++b) if (table[b].flat_chance > 0.0f) any = true;
    if (!any) return;

    const float R = wp.radius;
    const float sea = table.sea_level;
    // Sixteen directions without trigonometry: the axes, the diagonals and
    // the eight between them (cos and sin of 22.5 degrees as literals).
    const float c1 = 0.92387953f, s1 = 0.38268343f, d = 0.70710678f;
    const float dx16[16] = {1.0f, c1, d, s1, 0.0f, -s1, -d, -c1, -1.0f, -c1, -d, -s1, 0.0f, s1, d, c1};
    const float dz16[16] = {0.0f, s1, d, c1, 1.0f, c1, d, s1, 0.0f, -s1, -d, -c1, -1.0f, -c1, -d, -s1};
    auto height_at = [&](float x, float z) {
        return terrain_height(w, wp, table, x, z, std::sqrt(x * x + z * z) / R);
    };

    const int n = static_cast<int>(std::ceil(R / ft.cell));
    for (int j = -n; j < n; ++j) {
        for (int i = -n; i < n; ++i) {
            // Jitter inside the middle 56% of the cell: with the outer edge
            // under 0.22 cell (checked at load), two sites never touch.
            const float ux = tree_unit(tree_hash(i, j, w.s_flats, 0u));
            const float uz = tree_unit(tree_hash(i, j, w.s_flats, 1u));
            const float x = (static_cast<float>(i) + 0.22f + 0.56f * ux) * ft.cell;
            const float z = (static_cast<float>(j) + 0.22f + 0.56f * uz) * ft.cell;
            if (x * x + z * z > 0.81f * R * R) continue;

            int   bio[4];
            float bw[4];
            const int nb = biome_mix(w, wp, x, z, bio, bw);
            if (nb == 0) continue;
            float chance = 0.0f;
            int dom = 0;
            for (int k = 0; k < nb; ++k) {
                chance = chance + bw[k] * table[bio[k]].flat_chance;
                if (bw[k] > bw[dom]) dom = k;
            }
            if (tree_unit(tree_hash(i, j, w.s_flats, 2u)) >= chance) continue;

            const float ur = tree_unit(tree_hash(i, j, w.s_flats, 3u));
            const float radius = ft.radius_min + (ft.radius_max - ft.radius_min) * ur;
            const float sh = radius * ft.shoulder;
            const float shoulder = sh > ft.shoulder_min ? sh : ft.shoulder_min;
            const float outer = radius + shoulder;

            // No river clearance since v48: layer 5's channels are dry valleys
            // (see tree_at_cell), and the grade test below already refuses a
            // pad over a valley's banks. ADR-015: clear of the ring, by
            // `river_clear` (named when it served the channels too): how far a
            // pad's eased shoulder must stay from something that cuts the
            // ground. The gate has to be here rather than in
            // the grade test below, because that test compares the shoulder's
            // FAR END against the level and says nothing about the gradient
            // along it: the ring's skirt crosses the middle of a shoulder,
            // passes the endpoint test, and validate measured 26.4 rise/run.
            if (wall_near(w, table, x, z, outer + ft.river_clear)) continue;

            // The pad: centre, half radius, radius. Its mean is the level.
            const float hc = height_at(x, z);
            float sum = hc, lo = hc, hi = hc;
            int cnt = 1;
            for (int ring = 1; ring <= 2; ++ring) {
                const float rr = radius * 0.5f * static_cast<float>(ring);
                for (int a = 0; a < 16; ++a) {
                    const float h = height_at(x + dx16[a] * rr, z + dz16[a] * rr);
                    sum = sum + h;
                    if (h < lo) lo = h;
                    if (h > hi) hi = h;
                    ++cnt;
                }
            }
            const float level = sum / static_cast<float>(cnt);
            if (lo < sea + ft.shore) continue;
            // Already gentle: across the pad, and out to the shoulder's edge,
            // where the eased ring has to meet the land again.
            if (hi - lo > ft.max_grade * 2.0f * radius) continue;
            bool ok = true;
            for (int a = 0; a < 16 && ok; ++a) {
                const float h = height_at(x + dx16[a] * outer, z + dz16[a] * outer);
                const float dh = h - level;
                if (h < sea + 0.5f * ft.shore) ok = false;
                if (dh > ft.max_grade * outer || -dh > ft.max_grade * outer) ok = false;
            }
            if (!ok) continue;
            // ... and the shoulder WALKABLE along its whole length, measured as
            // validate measures it (eight steps out from the pad's edge, plus
            // one past it): the endpoint test above bounds the rise from the
            // level to the far edge and says nothing about the gradient along
            // the way, which rough ground round a pad (v49's roughness mask)
            // took to 0.78 rise over run. The sites under construction are
            // not in fgrid yet, so terrain_height here is the unflattened
            // ground and flat_apply gives what the pad will make of it.
            for (int a = 0; a < 16 && ok; ++a) {
                const float step = shoulder / 8.0f;
                float prev = level;
                for (int k = 1; k <= 9 && ok; ++k) {
                    const float rr = radius + step * static_cast<float>(k);
                    const float px = x + dx16[a] * rr, pz = z + dz16[a] * rr;
                    const float h = flat_apply(height_at(px, pz), px, pz, x, z, radius, shoulder, level);
                    const float g = h > prev ? h - prev : prev - h;
                    if (g > kFlatShoulderMax * step) ok = false;
                    prev = h;
                }
            }
            if (!ok) continue;

            SeedWorld::FlatSite f;
            f.x = x;
            f.z = z;
            f.radius = radius;
            f.shoulder = shoulder;
            f.level = level;
            f.id = flat_id(i, j);
            f.biome = bio[dom];
            w.flats.push_back(f);
        }
    }

    // Binned on the river grid's geometry, into every bin the site or its
    // tree clearance touches, so a lookup reads one bin.
    const float Rg = 0.5f * w.rgrid_cell * static_cast<float>(w.rgrid_n);
    w.fgrid.assign(static_cast<size_t>(w.rgrid_n) * w.rgrid_n, std::vector<int>());
    for (size_t s = 0; s < w.flats.size(); ++s) {
        const SeedWorld::FlatSite& f = w.flats[s];
        const float pad = f.radius + f.shoulder + ft.tree_clear + 8.0f;
        const int i0 = std::max(0, static_cast<int>((f.x - pad + Rg) / w.rgrid_cell));
        const int i1 = std::min(w.rgrid_n - 1, static_cast<int>((f.x + pad + Rg) / w.rgrid_cell));
        const int j0 = std::max(0, static_cast<int>((f.z - pad + Rg) / w.rgrid_cell));
        const int j1 = std::min(w.rgrid_n - 1, static_cast<int>((f.z + pad + Rg) / w.rgrid_cell));
        for (int jj = j0; jj <= j1; ++jj)
            for (int ii = i0; ii <= i1; ++ii)
                w.fgrid[static_cast<size_t>(jj) * w.rgrid_n + ii].push_back(static_cast<int>(s));
    }
}

// --- layer 11: sites (ADR-015 decision 6) -----------------------------------
//
// Layer 5b's shape, widened to a LIST of kinds the way layer 9 was widened to
// a list of rock kinds: a kind owns a candidate grid, a jitter and its rolls,
// and a candidate is a pure function of its cell. What is new is that most
// kinds want a COUNT a world rather than a density, and a count needs the
// candidates ranked -- so they are collected, sorted by a key drawn from each
// candidate's own hash, and taken greedily while `spacing_m` and `spread_cos`
// allow. A hash key rather than cell order, because cell order walks -z to +z
// and would put every site of a kind in the same corner of the world.
void build_sites(SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                 const SpawnPoint* spawn) {
    if (spawn == nullptr) {
        w.sites.clear();
        w.site_segs.clear();
        w.sgrid.clear();
        w.site_count.assign(table.sites.kinds.size(), 0);
        w.site_relax.assign(table.sites.kinds.size(), 0);
        w.site_reject.assign(table.sites.kinds.size() * SeedWorld::kSiteRejects, 0);
        w.site_cands.assign(table.sites.kinds.size(), 0);
    } else {
        // The anchored pass adds to what the first one placed, so the grid is
        // rebuilt at the end and the spacing rule sees both.
        w.sgrid.clear();
    }
    const SiteTable& st = table.sites;
    if (!st.present || !wp.sites || w.rgrid_n <= 0 || st.kinds.empty()) return;

    const float R   = wp.radius;
    const float sea = table.sea_level;
    // Sixteen directions without trigonometry, as build_flats takes them.
    const float c1 = 0.92387953f, s1 = 0.38268343f, dg = 0.70710678f;
    const float dx16[16] = {1.0f, c1, dg, s1, 0.0f, -s1, -dg, -c1, -1.0f, -c1, -dg, -s1, 0.0f, s1, dg, c1};
    const float dz16[16] = {0.0f, s1, dg, c1, 1.0f, c1, dg, s1, 0.0f, -s1, -dg, -c1, -1.0f, -c1, -dg, -s1};
    auto height_at = [&](float x, float z) {
        return terrain_height(w, wp, table, x, z, std::sqrt(x * x + z * z) / R);
    };

    // land_fraction is a share of the land's own disc (v38).
    const double disc_area = 3.14159265358979 * static_cast<double>(wp.land_radius) * static_cast<double>(wp.land_radius);
    const double land_m2   = disc_area * static_cast<double>(w.land_fraction);

    struct Cand {
        float x, z, level, floor_y, hmin, hmean, top;
        uint32_t key;
        int i, j, biome;
        int seg_begin, seg_count;   // into `segs` below, for a trench kind
        bool ridge;                 // met on_high_ground / on_saddle, if asked
    };
    std::vector<Cand> cand;
    // A TRENCH IS 180 m LONG AND ITS CENTRE SAYS NOTHING ABOUT ITS ENDS.
    // Every test used to be asked at the middle, so an aqueduct's far end
    // could lie across a flat site's shoulder or through another site --
    // measured, layer 5b's steepest shoulder went 0.52 to 0.99 rise/run and
    // the overlap counter read 1 a seed. The wander is a pure function of the
    // cell, so it is generated with the candidate and the tests walk it.
    std::vector<SeedWorld::SiteSeg> segs;

    // Which landmass the spawn is on, for an anchored kind: a shrine the
    // player cannot walk to is not the guarantee decision 6 asks for, and on
    // this archipelago 12.6% of a seed's land is on foot from the spawn.
    std::vector<int> comp;
    int comp_n = 0, spawn_home = -1;
    if (spawn != nullptr) {
        land_components(w, comp, comp_n);
        spawn_home = landmass_at(w, comp, spawn->x, spawn->z);
    }

    for (size_t ki = 0; ki < st.kinds.size(); ++ki) {
        const SiteKind& k = st.kinds[ki];
        if ((spawn != nullptr) != k.anchor_spawn) continue;
        const float sh    = site_shoulder(k);
        const float outer = k.radius_m + sh;
        const float claim = outer + st.clear;
        const float spacing = k.spacing_m > 0.0f ? k.spacing_m : st.spacing_m;
        const uint32_t k0 = static_cast<uint32_t>(ki) * 16u;   // each kind its own rolls

        // The candidate grid. A density kind spaces its cells so one site a
        // cell IS the density; a count kind oversamples, because a candidate
        // that fails every terrain test is not a site and the count still has
        // to be met.
        //
        // OVER THE KIND'S OWN BIOMES' LAND, not the world's. Sized against
        // the whole disc first, and a kind that lives in one biome got an
        // effective oversample of two rather than twenty-four: the war
        // temple wants highland, 11% of land, so a 1000 m grid left about
        // ten candidate cells in the right biome and `on_saddle` took the
        // rest. Measured, counts came out 0.0 of 3 for the war temple, 0.0
        // of 1 for the sky-temple and 0.1 of 3 for the drowned temple. The
        // share is the table's own area_fraction, floored for the geometric
        // rows (olympus has none: decision 2 places it by radius).
        const int kSiteOversample = 72;
        float cell;
        if (k.per_km2 > 0.0f) {
            cell = 1000.0f / std::sqrt(k.per_km2);
        } else {
            double share = 0.0;
            for (size_t b = 0; b < table.size() && b < k.biome_min.size(); ++b)
                if (k.biome_min[b] > 0.0f)
                    share += table[b].placed_by_geometry()
                             ? 0.04 : static_cast<double>(table[b].area_fraction);
            if (share < 0.02) share = 0.02;
            const double want = static_cast<double>(k.count_max) * kSiteOversample;
            cell = static_cast<float>(std::sqrt(land_m2 * share / (want > 1.0 ? want : 1.0)));
        }
        // AN ANCHORED KIND NEEDS CANDIDATES NEAR THE SPAWN, which is not the
        // same as enough of them in the world: its guarantee is local. Sized
        // so the anchor's own reach holds about two hundred cells, because
        // what has to be satisfied is "one of these is within anchor_max_m of
        // one particular point" and a world-wide average says nothing about
        // that.
        if (k.anchor_spawn && k.anchor_max_m > 0.0f) {
            // A kind that must stand BESIDE another biome has only a band along
            // a border to stand in, which the coarser grid mostly stepped over
            // (the hut: 0 of 1 on a seed, 15 in 200 out of range).
            const float local = k.anchor_max_m / (k.needs.beside >= 0 ? 20.0f : 8.0f);
            if (local < cell) cell = local;
        }
        if (cell < 2.0f * claim) cell = 2.0f * claim;   // two sites of a kind never share a cell

        // How many this seed wants, drawn from the row's range.
        int want_count = 0;
        if (k.per_km2 <= 0.0f) {
            const float u = tree_unit(tree_hash(static_cast<int>(ki), 7777, w.s_sites, k0 + 9u));
            want_count = k.count_min +
                         static_cast<int>(u * static_cast<float>(k.count_max - k.count_min + 1));
            if (want_count > k.count_max) want_count = k.count_max;
        }

        cand.clear();
        const int n = static_cast<int>(std::ceil(R / cell));
        for (int j = -n; j < n; ++j) {
            for (int i = -n; i < n; ++i) {
                const float ux = tree_unit(tree_hash(i, j, w.s_sites, k0 + 0u));
                const float uz = tree_unit(tree_hash(i, j, w.s_sites, k0 + 1u));
                const float x = (static_cast<float>(i) + 0.15f + 0.70f * ux) * cell;
                const float z = (static_cast<float>(j) + 0.15f + 0.70f * uz) * cell;
                const float r2 = x * x + z * z;
                if (r2 > 0.81f * R * R) continue;

                // Which side of the ring. Cheapest real test there is.
                int* why = &w.site_reject[ki * SeedWorld::kSiteRejects];
                if (w.r_wall_m > 0.0f && table.wall.present && k.where != SITE_EITHER) {
                    const float r_m = std::sqrt(r2);
                    const bool outside = r_m > w.r_wall_m;
                    if ((k.where == SITE_OUTSIDE) != outside) { ++why[0]; continue; }
                }
                // Land, by layer 0: the same definition the cells, the quotas
                // and validate use, and one noise stack rather than a field
                // evaluation.
                if (layer0_mask(x, z, std::sqrt(r2) / R, w.l0, 0.0f) <= wp.sea_level) { ++why[1]; continue; }
                // Claimed ground: the ring, a flat site, a cave mouth, and a
                // site of any kind already placed.
                if (ground_claimed(w, table, x, z, claim)) { ++why[2]; continue; }

                int   bio[4];
                float bw[4];
                const int nb = biome_mix(w, wp, x, z, bio, bw);
                if (nb == 0) { ++why[1]; continue; }
                {
                    float land = 0.0f, sharp = 0.0f, sw[4];
                    for (int e = 0; e < nb; ++e) {
                        land = land + bw[e];
                        float pw = 1.0f;
                        for (int q = 0; q < st.blend_sharpen; ++q) pw = pw * bw[e];
                        sw[e] = pw;
                        sharp = sharp + pw;
                    }
                    if (sharp > 0.0f) for (int e = 0; e < nb; ++e) bw[e] = sw[e] / sharp * land;
                }
                int dom = 0;
                bool fits = false;
                for (int e = 0; e < nb; ++e) {
                    if (bw[e] > bw[dom]) dom = e;
                    const float need = static_cast<size_t>(bio[e]) < k.biome_min.size()
                                       ? k.biome_min[static_cast<size_t>(bio[e])] : 0.0f;
                    if (need > 0.0f && bw[e] >= need) fits = true;
                }
                if (!fits) { ++why[3]; continue; }

                // No channel test since v48: layer 5's channels are dry valleys
                // (see tree_at_cell), so a site may stand in one and none needs
                // to be near one. why[4] is no longer counted.

                // A cave under the footprint. A crater is metres deep and a
                // cave's whole guarantee is `cover` metres of rock over it,
                // so a bowl dug over a tunnel would breach it -- and the
                // caves are already placed, so it is the site that gives way.
                if (cave_bottom_in_box(w, x - outer, z - outer, x + outer, z + outer, 0.0f) < 3.0e38f) {
                    ++why[5];
                    continue;
                }

                // The ground: the middle, then two rings. The same 33 samples
                // build_flats takes, for the same reason -- the level has to
                // describe the footprint and not one point of it.
                const float hc = height_at(x, z);
                float sum = hc, lo = hc, hi = hc;
                int cnt = 1;
                for (int ring = 1; ring <= 2; ++ring) {
                    const float rr = k.radius_m * 0.5f * static_cast<float>(ring);
                    for (int a = 0; a < 16; ++a) {
                        const float h = height_at(x + dx16[a] * rr, z + dz16[a] * rr);
                        sum = sum + h;
                        if (h < lo) lo = h;
                        if (h > hi) hi = h;
                        ++cnt;
                    }
                }
                const float mean = sum / static_cast<float>(cnt);
                if (hi - lo > k.needs.max_slope * 2.0f * k.radius_m) { ++why[6]; continue; }

                // Beside another biome (v53): some way within beside_m the
                // ground is mostly that one's. Two rings, so a spur of it
                // nearer than the outer one is not stepped over. Counted with
                // the biome test: it is one.
                if (k.needs.beside >= 0) {
                    bool beside = false;
                    for (int ring = 1; ring <= 2 && !beside; ++ring) {
                        const float rr = k.needs.beside_m * 0.5f * static_cast<float>(ring);
                        for (int a = 0; a < 16 && !beside; ++a) {
                            int   sb[4];
                            float sw[4];
                            const int sn = biome_mix(w, wp, x + dx16[a] * rr, z + dz16[a] * rr, sb, sw);
                            for (int e = 0; e < sn; ++e)
                                if (sb[e] == k.needs.beside && sw[e] >= 0.5f) beside = true;
                        }
                    }
                    if (!beside) { ++why[3]; continue; }
                }

                // The reference level, and the floor the stamp cuts to.
                // `min` guarantees the floor is under everything the
                // footprint sampled; `mean` balances cut and fill and can
                // leave a lip downhill. Decision 6 leaves it open, so it is
                // data and the sweep is a table edit.
                const float level = (k.level_from == SITE_LEVEL_MIN) ? lo : mean;
                const float floor_y = level - k.depth_m;

                // Above or below the sea, measured on the FLOOR -- which is
                // what "a drowned temple" and "a crater that does not fill
                // with seawater" both mean. Water is a half-space (ADR-006):
                // any air under sea level is water, by the depth test, with
                // no connectivity and nothing to go wrong.
                if (k.needs.above_sea_m > -1.0e8f && floor_y < sea + k.needs.above_sea_m) { ++why[7]; continue; }
                if (k.needs.below_sea_m > -1.0e8f && floor_y > sea - k.needs.below_sea_m) { ++why[7]; continue; }
                if (k.needs.above_sea_m <= -1.0e8f && k.needs.below_sea_m <= -1.0e8f &&
                    lo < sea + st.shore) { ++why[7]; continue; }

                // "On a pass or ridge" is TWO shapes and they are different
                // places. A summit is a local maximum: most ways out go down.
                // A pass is a saddle: it descends along one axis and rises
                // across it, which is somewhere a player has to walk THROUGH
                // rather than somewhere they choose to climb.
                bool ridge_ok = true;
                if (k.needs.on_high_ground || k.needs.on_saddle) {
                    float dh[8];
                    const float rr = outer;
                    for (int a = 0; a < 8; ++a)
                        dh[a] = height_at(x + dx16[a * 2] * rr, z + dz16[a * 2] * rr) - hc;
                    if (k.needs.on_high_ground) {
                        int down = 0;
                        for (int a = 0; a < 8; ++a) if (dh[a] < 0.0f) ++down;
                        if (down < 5) { ++why[8]; ridge_ok = false; }
                    } else {
                        // One of the four axes must fall at BOTH ends while
                        // the axis square to it rises at both: that is a
                        // saddle and nothing else is.
                        // Of eight directions, a + 4 is the one OPPOSITE a.
                        // Written as a + 2 first, which is ninety degrees
                        // round, so the test asked for two adjacent
                        // directions to fall and the other two to rise --
                        // which is a corner and not a pass. The war temple
                        // came out 0.0 of 3 on every seed of 40.
                        bool saddle = false;
                        for (int a = 0; a < 4 && !saddle; ++a) {
                            const int b = a + 4;
                            const int c = (a + 2) % 4, d2 = c + 4;
                            if (dh[a] < 0.0f && dh[b] < 0.0f && dh[c] > 0.0f && dh[d2] > 0.0f)
                                saddle = true;
                        }
                        if (!saddle) { ++why[8]; ridge_ok = false; }
                    }
                }

                Cand cd;
                cd.ridge = ridge_ok;
                cd.seg_begin = 0;
                cd.seg_count = 0;
                if (k.stamp == SITE_STAMP_TRENCH || k.stamp == SITE_STAMP_ARCH) {
                    cd.seg_begin = static_cast<int>(segs.size());
                    float hx = tree_unit(tree_hash(i, j, w.s_sites, k0 + 5u)) * 2.0f - 1.0f;
                    float hz = tree_unit(tree_hash(i, j, w.s_sites, k0 + 6u)) * 2.0f - 1.0f;
                    float qq = hx * hx + hz * hz;
                    if (!(qq > 0.05f)) { hx = 1.0f; hz = 0.0f; qq = 1.0f; }
                    float inv = 1.0f / std::sqrt(qq);
                    hx *= inv; hz *= inv;
                    const float seg = k.length_m / static_cast<float>(k.segments);
                    float px = x - hx * k.length_m * 0.5f;
                    float pz = z - hz * k.length_m * 0.5f;
                    bool bad = false;
                    for (int e = 0; e < k.segments; ++e) {
                        const float tx = tree_unit(tree_hash(i, j, w.s_sites,
                                             k0 + 7u + static_cast<uint32_t>(e) * 2u)) * 2.0f - 1.0f;
                        const float tz = tree_unit(tree_hash(i, j, w.s_sites,
                                             k0 + 8u + static_cast<uint32_t>(e) * 2u)) * 2.0f - 1.0f;
                        const float nx = hx + tx * k.turn, nz = hz + tz * k.turn;
                        const float q2 = nx * nx + nz * nz;
                        if (q2 > 0.05f) { inv = 1.0f / std::sqrt(q2); hx = nx * inv; hz = nz * inv; }
                        SeedWorld::SiteSeg g;
                        g.ax = px; g.az = pz;
                        px += hx * seg; pz += hz * seg;
                        g.bx = px; g.bz = pz;
                        segs.push_back(g);
                        // Every vertex answers the same questions the middle
                        // did: claimed ground, a channel, and the disc --
                        // the START too (the first segment's `a`), which
                        // until v34 nothing asked: a channel could begin
                        // inside a flat site's shoulder, which a 3 m trench
                        // hid and an 11 m one did not (validate's flat
                        // sites, 2.53 rise over run).
                        for (int vi = e == 0 ? 0 : 1; vi < 2 && !bad; ++vi) {
                            const float vx = vi == 0 ? g.ax : g.bx, vz = vi == 0 ? g.az : g.bz;
                            if (vx * vx + vz * vz > 0.81f * R * R) bad = true;
                            if (!bad && ground_claimed(w, table, vx, vz, claim)) bad = true;
                            // A trench crossing a channel was refused until
                            // v48; channels are dry valleys now.
                        }
                    }
                    cd.seg_count = k.segments;
                    if (bad) { ++why[2]; segs.resize(static_cast<size_t>(cd.seg_begin)); continue; }
                }
                cd.x = x; cd.z = z;
                cd.level = level; cd.floor_y = floor_y;
                cd.hmin = lo; cd.hmean = mean; cd.top = hc;
                cd.key = tree_hash(i, j, w.s_sites, k0 + 4u);
                cd.i = i; cd.j = j; cd.biome = bio[dom];
                cand.push_back(cd);
                ++w.site_cands[ki];
            }
        }

        // The order candidates are offered in. `hash` is a deterministic
        // random subset with no positional bias; `highest` takes the highest
        // ground, which is what makes "the Olympus summit" true rather than
        // approximated. Ties break on the cell so the sort is total.
        if (k.order == SITE_ORDER_HIGHEST) {
            std::sort(cand.begin(), cand.end(), [](const Cand& a, const Cand& b) {
                if (a.top != b.top) return a.top > b.top;
                return a.key < b.key;
            });
        } else {
            std::sort(cand.begin(), cand.end(), [](const Cand& a, const Cand& b) {
                if (a.key != b.key) return a.key < b.key;
                return (a.i != b.i) ? a.i < b.i : a.j < b.j;
            });
        }

        // Take them. A kind with a count relaxes rather than falling short --
        // decision 6 asks for the count on every seed -- but the rung it
        // reached is RECORDED, because a count met by dropping `spread` is a
        // count check passing while it defeats the spread check beside it.
        // Rung 1 drops spread, rung 2 drops spacing to other sites.
        // THE ANCHORED SITE IS TAKEN FIRST, so the rest of its kind spread
        // from it rather than from wherever the hash happened to start. The
        // pick is the NEAREST candidate to the spawn inside [min_m, max_m] on
        // the spawn's own landmass -- nearest rather than hashed, because
        // this one is a guarantee and not a scatter. min_m is not decoration:
        // a pad laid over the spawn would move the ground the spawn was
        // chosen on, and the spawn is already recorded by then.
        // A density kind has no count to meet, so it has nothing to relax
        // FOR: walking the ladder for one only recorded a rung nobody asked
        // for, and the report then said every ruin in the world was placed
        // under a relaxed rule.
        const int kRungs = k.per_km2 > 0.0f ? 0 : 3;
        const size_t before = w.sites.size();
        // `all` takes the whole count this way, each apart_m from the last.
        const int kPicks = k.anchor_all ? want_count : 1;
        for (int pick = 0; pick < kPicks && k.anchor_spawn && spawn != nullptr && !cand.empty(); ++pick) {
            int best = -1;
            float best_d = 3.4e38f;
            // Three rungs, each said out loud. The spawn's own landmass is
            // the point of the anchor -- a shrine across water is not the
            // start of the opening loop -- so it is given up LAST, and only
            // because 47 seeds in 200 start on a landmass under sixteen
            // cells and some of those hold no ground a shrine can stand on.
            // What survives on every seed is "the nearest shrine to the
            // spawn", and the report says which rung each seed used.
            // `prefer` swaps the middle rung: off the landmass before past
            // max_m (home in range, any in range, then anything).
            for (int widen = 0; widen < 3 && best < 0; ++widen) {
                const float lo = k.anchor_min_m;
                const float hi = widen == 0 || (k.anchor_prefer_home && widen == 1) ? k.anchor_max_m : 3.4e38f;
                const bool home_only = k.anchor_prefer_home ? widen == 0 : widen < 2;
                for (size_t m = 0; m < cand.size(); ++m) {
                    const float dx = cand[m].x - spawn->x, dz = cand[m].z - spawn->z;
                    const float d = std::sqrt(dx * dx + dz * dz);
                    if (!cand[m].ridge) continue;
                    if (d < lo || d > hi) continue;
                    if (home_only && !k.anchor_any_landmass &&
                        landmass_at(w, comp, cand[m].x, cand[m].z) != spawn_home)
                        continue;
                    // The anchored pick is still a PLACEMENT and obeys the
                    // spacing rule: without this it was the one site that
                    // could land on top of another, and the overlap counter
                    // read 1 a seed.
                    bool near_other = false;
                    for (size_t q = 0; q < w.sites.size() && !near_other; ++q) {
                        const SeedWorld::Site& o = w.sites[q];
                        const SiteKind& ok = st.kinds[static_cast<size_t>(o.kind)];
                        float need = outer + ok.radius_m + site_shoulder(ok) + spacing;
                        if (o.kind == static_cast<int>(ki) && k.anchor_apart_m > need) need = k.anchor_apart_m;
                        if (site_shape_distance(w, o, cand[m].x, cand[m].z) < need) near_other = true;
                    }
                    if (near_other) continue;
                    if (d < best_d) { best_d = d; best = static_cast<int>(m); }
                }
                if (best < 0 && w.site_relax[ki] < widen + 1) w.site_relax[ki] = widen + 1;   // past max_m, then off the landmass
            }
            if (best >= 0) {
                const Cand& cd = cand[static_cast<size_t>(best)];
                SeedWorld::Site site;
                site.id = site_id(static_cast<int>(ki), cd.i, cd.j);
                site.kind = static_cast<int>(ki);
                site.biome = cd.biome;
                site.x = cd.x; site.z = cd.z;
                site.level = cd.level;
                site.floor_y = cd.floor_y;
                site.seg_begin = 0;
                site.seg_count = 0;
                if (cd.seg_count > 0) {
                    site.seg_begin = static_cast<int>(w.site_segs.size());
                    for (int e = 0; e < cd.seg_count; ++e)
                        w.site_segs.push_back(segs[static_cast<size_t>(cd.seg_begin + e)]);
                    site.seg_count = cd.seg_count;
                }
                w.sites.push_back(site);
                ++w.site_count[ki];
            }
        }
        for (int rung = 0; rung <= kRungs; ++rung) {
            if (k.per_km2 <= 0.0f && static_cast<int>(w.sites.size() - before) >= want_count) break;
            if (rung > 0) w.site_relax[ki] = rung;
            for (size_t m = 0; m < cand.size(); ++m) {
                if (k.per_km2 <= 0.0f && static_cast<int>(w.sites.size() - before) >= want_count) break;
                const Cand& cd = cand[m];
                // The rarest NEED is the last thing given up, after the
                // spread and the spacing: a war temple off its pass is still
                // a war temple, where three of them in a cluster is not three
                // boss candidates.
                if (rung < 3 && !cd.ridge) continue;
                // Already taken at an easier rung?
                bool taken = false;
                for (size_t q = before; q < w.sites.size() && !taken; ++q)
                    if (w.sites[q].id == site_id(static_cast<int>(ki), cd.i, cd.j)) taken = true;
                if (taken) continue;

                // Spacing to EVERY site already placed, of any kind: the
                // footprints must not meet, so it is measured between them.
                // Measured between SHAPES, both ways: a candidate's own
                // polyline against each placed site's. The last rung still
                // refuses an OVERLAP -- two stamps on one piece of ground is
                // terrain nobody designed, and terrain_height applies only
                // the first it finds.
                // BOTH WAYS, and that is not belt and braces. Measuring the
                // candidate's points against the placed site's SHAPE is
                // continuous on the placed side and sampled on the
                // candidate's, so a disc sitting against the MIDDLE of a
                // trench the candidate is about to lay is missed -- the
                // vertices are tested and the span between them is not. One
                // pair in sixty seeds got through that way, and it took an
                // order-independent recount to see it at all.
                const float gap = (rung < 2) ? spacing : 0.0f;
                bool clash = false;
                for (size_t q = 0; q < w.sites.size() && !clash; ++q) {
                    const SeedWorld::Site& o = w.sites[q];
                    const SiteKind& ok = st.kinds[static_cast<size_t>(o.kind)];
                    const float need = outer + ok.radius_m + site_shoulder(ok) + gap;
                    const float d = shape_gap(
                        o.seg_count > 0 ? &w.site_segs[static_cast<size_t>(o.seg_begin)] : nullptr,
                        o.seg_count, o.x, o.z,
                        cd.seg_count > 0 ? &segs[static_cast<size_t>(cd.seg_begin)] : nullptr,
                        cd.seg_count, cd.x, cd.z);
                    if (d < need) clash = true;
                }
                if (clash) continue;

                // Spread: a minimum angular separation from this kind's own
                // sites, as the COSINE of the angle. `dot(a, b) < spread_cos`
                // on unit directions, so no trigonometry reaches the hash --
                // turning degrees into a cosine at load would be libm feeding
                // an ordered search, which is what invariant 9 forbids.
                if (rung < 1 && k.spread_cos < 1.0f) {
                    const float r_a = std::sqrt(cd.x * cd.x + cd.z * cd.z);
                    if (r_a > 0.0f) {
                        const float ax = cd.x / r_a, az = cd.z / r_a;
                        for (size_t q = before; q < w.sites.size() && !clash; ++q) {
                            const SeedWorld::Site& o = w.sites[q];
                            const float r_b = std::sqrt(o.x * o.x + o.z * o.z);
                            if (r_b <= 0.0f) continue;
                            if ((ax * o.x + az * o.z) / r_b > k.spread_cos) clash = true;
                        }
                    }
                    if (clash) continue;
                }

                SeedWorld::Site site;
                site.id = site_id(static_cast<int>(ki), cd.i, cd.j);
                site.kind = static_cast<int>(ki);
                site.biome = cd.biome;
                site.x = cd.x; site.z = cd.z;
                site.level = cd.level;
                site.floor_y = cd.floor_y;
                site.seg_begin = 0;
                site.seg_count = 0;

                // A trench wanders from its middle, the cave tunnel's own
                // rule: nudge the heading and renormalise with sqrt, so no
                // angle and no libm ever enters it.
                if (cd.seg_count > 0) {
                    site.seg_begin = static_cast<int>(w.site_segs.size());
                    for (int e = 0; e < cd.seg_count; ++e)
                        w.site_segs.push_back(segs[static_cast<size_t>(cd.seg_begin + e)]);
                    site.seg_count = cd.seg_count;
                }
                w.sites.push_back(site);
                ++w.site_count[ki];
            }
        }
    }

    // NO TWO STAMPS ON ONE PIECE OF GROUND, as a property of the result
    // rather than of the search. terrain_height applies `site_at`, which
    // returns the FIRST site in a bin whose footprint holds the point, so an
    // overlap is ground nobody designed with one of its two stamps silently
    // ignored -- the rule has to hold, not merely be aimed at.
    //
    // The take loop aims at it and measured ONE pair in sixty seeds that it
    // let through; this sweep is the same question asked of the finished
    // list, which is both order-independent and the thing terrain_height
    // actually depends on. The later site of a clashing pair goes, and the
    // drop is COUNTED rather than silent, because a kind that started losing
    // sites here would otherwise come up short with no reason given.
    {
        std::vector<char> drop(w.sites.size(), 0);
        for (size_t m = 0; m < w.sites.size(); ++m) {
            if (drop[m]) continue;
            const SiteKind& km = st.kinds[static_cast<size_t>(w.sites[m].kind)];
            const float om = km.radius_m + site_shoulder(km);
            for (size_t q = m + 1; q < w.sites.size(); ++q) {
                if (drop[q]) continue;
                const SiteKind& kq = st.kinds[static_cast<size_t>(w.sites[q].kind)];
                const float d = shape_gap(
                    w.sites[m].seg_count > 0 ? &w.site_segs[static_cast<size_t>(w.sites[m].seg_begin)] : nullptr,
                    w.sites[m].seg_count, w.sites[m].x, w.sites[m].z,
                    w.sites[q].seg_count > 0 ? &w.site_segs[static_cast<size_t>(w.sites[q].seg_begin)] : nullptr,
                    w.sites[q].seg_count, w.sites[q].x, w.sites[q].z);
                if (d < om + kq.radius_m + site_shoulder(kq)) { drop[q] = 1; ++w.site_overlap_seen; }
            }
        }
        if (w.site_overlap_seen > 0) {
            std::vector<SeedWorld::Site> keep;
            std::vector<SeedWorld::SiteSeg> kseg;
            keep.reserve(w.sites.size());
            for (size_t m = 0; m < w.sites.size(); ++m) {
                if (drop[m]) { --w.site_count[static_cast<size_t>(w.sites[m].kind)]; continue; }
                SeedWorld::Site site = w.sites[m];
                if (site.seg_count > 0) {
                    const int at = static_cast<int>(kseg.size());
                    for (int e = 0; e < site.seg_count; ++e)
                        kseg.push_back(w.site_segs[static_cast<size_t>(site.seg_begin + e)]);
                    site.seg_begin = at;
                }
                keep.push_back(site);
            }
            w.sites.swap(keep);
            w.site_segs.swap(kseg);
        }
    }

    // Binned on the river grid's geometry, into every bin a footprint or its
    // clearance touches, so a lookup reads one bin. A trench is binned over
    // every segment's box, not over one disc round its middle.
    const float Rg = 0.5f * w.rgrid_cell * static_cast<float>(w.rgrid_n);
    w.sgrid.assign(static_cast<size_t>(w.rgrid_n) * w.rgrid_n, std::vector<int>());
    for (size_t m = 0; m < w.sites.size(); ++m) {
        const SeedWorld::Site& site = w.sites[m];
        const SiteKind& k = st.kinds[static_cast<size_t>(site.kind)];
        const float pad = k.radius_m + site_shoulder(k) + st.clear + 8.0f;
        float x0 = site.x, x1 = site.x, z0 = site.z, z1 = site.z;
        for (int e = 0; e < site.seg_count; ++e) {
            const SeedWorld::SiteSeg& g = w.site_segs[static_cast<size_t>(site.seg_begin + e)];
            x0 = std::min(x0, std::min(g.ax, g.bx)); x1 = std::max(x1, std::max(g.ax, g.bx));
            z0 = std::min(z0, std::min(g.az, g.bz)); z1 = std::max(z1, std::max(g.az, g.bz));
        }
        const int i0 = std::max(0, static_cast<int>((x0 - pad + Rg) / w.rgrid_cell));
        const int i1 = std::min(w.rgrid_n - 1, static_cast<int>((x1 + pad + Rg) / w.rgrid_cell));
        const int j0 = std::max(0, static_cast<int>((z0 - pad + Rg) / w.rgrid_cell));
        const int j1 = std::min(w.rgrid_n - 1, static_cast<int>((z1 + pad + Rg) / w.rgrid_cell));
        for (int jj = j0; jj <= j1; ++jj)
            for (int ii = i0; ii <= i1; ++ii)
                w.sgrid[static_cast<size_t>(jj) * w.rgrid_n + ii].push_back(static_cast<int>(m));
    }
}

namespace {

// One biome's share of the blend at a point; several of its cells
// can be among the four.
float calm_weight(const SeedWorld& w, const WorldParams& wp, int calm, float x, float z) {
    int   bio[4];
    float bw[4];
    const int nb = biome_mix(w, wp, x, z, bio, bw);
    float s = 0.0f;
    for (int k = 0; k < nb; ++k) if (bio[k] == calm) s = s + bw[k];
    return s;
}

}  // namespace

void land_components(const SeedWorld& w, std::vector<int>& comp, int& count) {
    const int n = static_cast<int>(w.cells.size());
    comp.assign(n, -1);
    count = 0;
    std::vector<int> stack;
    for (int i = 0; i < n; ++i) {
        if (comp[i] >= 0 || !w.cells[i].mostly_land()) continue;
        const int id = count++;
        comp[i] = id;
        stack.push_back(i);
        while (!stack.empty()) {
            const int c = stack.back(); stack.pop_back();
            for (int k = w.graph.offset[c]; k < w.graph.offset[c + 1]; ++k) {
                const int nb = w.graph.list[k];
                if (comp[nb] >= 0 || !w.cells[nb].mostly_land()) continue;
                comp[nb] = id;
                stack.push_back(nb);
            }
        }
    }
}

int landmass_at(const SeedWorld& w, const std::vector<int>& comp, float x, float z) {
    if (comp.empty()) return -1;
    const int ci = w.lookup.nearest(w.pts, x, z);
    if (ci < 0 || ci >= static_cast<int>(comp.size())) return -1;
    return comp[ci];
}

// ADR-015 decision 4: one spawn per seed, from criteria.
//
// The seed draws a BEARING and the first candidate along it that meets every
// criterion wins, so which side of the world you start on is the seed's and
// not the geometry's. Before this it was "the passing point nearest the
// centre", which the inverted world turned into "nearest the rim" -- a rule
// about the shape of the disc rather than about the start.
//
// NO LIBM ANYWHERE IN HERE, and the reason is not invariant 9. find_spawn is
// downstream of the golden hash, so sin, cos and atan2 are formally allowed.
// They are still not used, because the REASON for invariant 9 reaches here:
// glibc and the MSVC CRT differ by an ULP, this is an ordered search, and one
// ULP can swap two candidates and move the spawn -- which would put two
// machines in one world at different places and invalidate a save's bed. So
// the bearing is a DIRECTION drawn by rejection sampling and normalised with
// sqrt (the house pattern), and the sweep rotates it by its own tangent step
// and renormalises, which is what the cave tunnels and the wall's ring walk
// already do.
SpawnPoint find_spawn(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table) {
    // build_world has already run this and the anchored sites were placed
    // from its answer. Searching again would search a world with those stamps
    // in it and could answer differently, so there is one answer and this is
    // where every later caller gets it.
    if (w.spawn_valid) return w.spawn;
    const float kStep      = 16.0f;   // search grid, metres
    const float kSpawnCore = 0.75f;   // calmest weight at the point
    const float kRingCalm  = 0.5f;    // ... and at each ring point
    const float kRing      = 60.0f;   // ring radius, metres
    const float kDry       = 1.5f;    // metres above sea at the point
    const float kRingDry   = 0.5f;    // ... and on the ring
    const float kMaxGrade  = 0.25f;   // rise over run, point to each ring point
    const float kTrunk     = 2.5f;    // metres clear of any trunk
    const float kWallClear = 120.0f;  // metres clear of the ring's footprint

    SpawnPoint out;
    if (table.size() == 0) return out;
    int calm = 0;
    for (size_t b = 1; b < table.size(); ++b)
        if (table[b].danger_preferred < table[static_cast<size_t>(calm)].danger_preferred)
            calm = static_cast<int>(b);
    out.biome = calm;

    const float R  = wp.radius;
    const float sea = table.sea_level;
    const float d = 0.70710678f;
    const float rx[8] = {1.0f, d, 0.0f, -d, -1.0f, -d, 0.0f, d};
    const float rz[8] = {0.0f, d, 1.0f, d, 0.0f, -d, -1.0f, -d};

    auto height_at = [&](float x, float z) {
        const float r = std::sqrt(x * x + z * z) / R;
        return terrain_height(w, wp, table, x, z, r);
    };
    // Today's tests, unchanged: the point is well inside the calmest biome,
    // dry, gentle over a 60 m ring, clear of channels and of trunks.
    auto passes = [&](float x, float z, float& ground) {
        if (calm_weight(w, wp, calm, x, z) < kSpawnCore) return false;
        ground = height_at(x, z);
        if (ground < sea + kDry) return false;
        for (int k = 0; k < 8; ++k) {
            const float px = x + rx[k] * kRing, pz = z + rz[k] * kRing;
            if (calm_weight(w, wp, calm, px, pz) < kRingCalm) return false;
            const float h = height_at(px, pz);
            if (h < sea + kRingDry) return false;
            const float dh = h - ground;
            if (dh > kMaxGrade * kRing || -dh > kMaxGrade * kRing) return false;
        }
        // A valley is no longer kept clear of (v48): it is dry ground.
        // Nobody starts inside a crater, on a shrine's pad or on the ring.
        // The ring was already excluded by the search band; the rest arrive
        // with layer 11, through the one claim question.
        if (ground_claimed(w, table, x, z, 2.0f)) return false;
        const float cell = table.trees.cell;
        const int ci = static_cast<int>(std::floor(x / cell));
        const int cj = static_cast<int>(std::floor(z / cell));
        for (int j = cj - 1; j <= cj + 1; ++j) {
            for (int i = ci - 1; i <= ci + 1; ++i) {
                TreeInstance t;
                if (!tree_at_cell(w, wp, table, i, j, t)) continue;
                const float tx = t.x - x, tz = t.z - z;
                if (tx * tx + tz * tz < kTrunk * kTrunk) return false;
            }
        }
        return true;
    };

    // --- the criteria -------------------------------------------------------
    const SpawnTable& st = table.spawn;
    std::vector<int> comp;
    int ncomp = 0;
    if (st.present) land_components(w, comp, ncomp);
    out.criteria = static_cast<int>(st.require.size());
    if (out.criteria > 8) out.criteria = 8;

    // The sea's edge, by marching outward in eight directions until the
    // ground drops under sea level (near_shore). Until v48 a river within
    // reach answered first (near_shore_or_river); channels are dry now.
    auto land_mask = [&](float x, float z) {
        const float r = std::sqrt(x * x + z * z) / R;
        return layer0_mask(x, z, r, w.l0, 0.0f) > wp.sea_level;
    };
    auto shore_distance = [&](float x, float z, float reach) {
        float best = 3.4e38f;
        const float step = 20.0f;
        for (int k = 0; k < 8; ++k) {
            for (float t = step; t <= reach; t += step) {
                // LAYER 0, not terrain_height: it is the same definition of
                // land the cell records, the quotas and validate all use, and
                // it is one noise stack against a full field evaluation.
                if (!land_mask(x + rx[k] * t, z + rz[k] * t)) { if (t < best) best = t; break; }
            }
        }
        return best;
    };
    // The nearest rock of a NAMED kind, over the cells that kind could
    // occupy. Phase 2 faked this -- copper_outcrop was any layer-9 outcrop,
    // because decision 5's ore kinds did not exist; since v24 they do and the
    // criterion walks the kind's own grid. The kind arrives as an INDEX,
    // resolved from the name by the loader, so nothing here compares a name.
    //
    // ONCE per seed per kind, not per candidate. Scanning the reach round
    // each point meant rocks_in_cells over ~360 cells for every candidate
    // that got this far, which is a few hundred full field evaluations
    // apiece -- 12 seeds did not finish in ten minutes. The nodes in the
    // search band do not move, so they are collected once and the check is a
    // loop over a list. Built lazily, per kind: a table with no
    // near_ore_kind criterion never pays, and one that names two does not
    // pay for a third.
    std::vector<std::vector<float> > ore_x(table.rocks.kinds.size()), ore_z(table.rocks.kinds.size());
    std::vector<std::vector<int> >   ore_home(table.rocks.kinds.size());
    std::vector<char> ore_built(table.rocks.kinds.size(), 0);
    auto build_ores = [&](int kind, float r_lo, float r_hi) {
        if (!table.rocks.present || kind < 0 || static_cast<size_t>(kind) >= table.rocks.kinds.size()) return;
        if (ore_built[static_cast<size_t>(kind)]) return;
        ore_built[static_cast<size_t>(kind)] = 1;
        const RockKind& rc = table.rocks.kinds[static_cast<size_t>(kind)];
        if (rc.cell <= 0.0f) return;
        std::vector<float>& ox = ore_x[static_cast<size_t>(kind)];
        std::vector<float>& oz = ore_z[static_cast<size_t>(kind)];
        std::vector<int>&   oh = ore_home[static_cast<size_t>(kind)];
        const int n = static_cast<int>(std::ceil(r_hi / rc.cell)) + 1;
        for (int j = -n; j < n; ++j) {
            for (int i = -n; i < n; ++i) {
                // The cell's own corner is enough to reject the whole annulus
                // miss: a cell is tens or hundreds of metres and the band is
                // kilometres deep.
                const float cx = (static_cast<float>(i) + 0.5f) * rc.cell;
                const float cz = (static_cast<float>(j) + 0.5f) * rc.cell;
                const float cr = std::sqrt(cx * cx + cz * cz);
                if (cr < r_lo - rc.cell || cr > r_hi + rc.cell) continue;
                RockInstance one;
                if (!rock_at_cell(w, wp, table, kind, i, j, one)) continue;
                ox.push_back(one.x);
                oz.push_back(one.z);
                oh.push_back(landmass_at(w, comp, one.x, one.z));
            }
        }
    };
    auto ore_distance = [&](int kind, float x, float z) {
        if (kind < 0 || static_cast<size_t>(kind) >= ore_x.size()) return 3.4e38f;
        const std::vector<float>& ox = ore_x[static_cast<size_t>(kind)];
        const std::vector<float>& oz = ore_z[static_cast<size_t>(kind)];
        const std::vector<int>&   oh = ore_home[static_cast<size_t>(kind)];
        float best = 3.4e38f;
        const int home = landmass_at(w, comp, x, z);
        for (size_t m = 0; m < ox.size(); ++m) {
            if (oh[m] != home) continue;
            const float dx = ox[m] - x, dz = oz[m] - z;
            const float dd = dx * dx + dz * dz;
            if (dd < best) best = dd;
        }
        return best < 3.0e38f ? std::sqrt(best) : 3.4e38f;
    };
    // ... and the nearest site of a NAMED kind. Phase 2 faked this --
    // satyr_shrine was any layer-5b flat site, 1.7 a seed over the whole
    // disc, which was unmeetable, so the criterion came out of `require`
    // rather than being tuned. Since v25 the kinds exist and it walks the
    // real list, with the kind arriving as an INDEX the loader resolved.
    //
    // ON THE SPAWN'S OWN LANDMASS, which is the whole reason this is a spawn
    // CRITERION rather than a shrine placed near the spawn after the fact.
    // Measured: on foot from spawn is 12.6% of a seed's land and the spawn
    // landmass holds 14.6% of it, over 32 landmasses a seed -- so a shrine
    // placed by its own scatter and merely NEAR the spawn is as likely as
    // not to be across water. The criterion cannot be satisfied by one that
    // is, and `spread` pushing a kind's sites apart makes that worse, not
    // better.
    auto site_distance = [&](int kind, float x, float z) {
        float best = 3.4e38f;
        const int home = landmass_at(w, comp, x, z);
        for (size_t m = 0; m < w.sites.size(); ++m) {
            const SeedWorld::Site& st_s = w.sites[m];
            if (kind >= 0 && st_s.kind != kind) continue;
            const float dx = st_s.x - x, dz = st_s.z - z;
            const float dd = std::sqrt(dx * dx + dz * dz);
            if (dd < best && landmass_at(w, comp, st_s.x, st_s.z) == home) best = dd;
        }
        return best;
    };
    // One criterion at a point. `measured` is what it found, for the report.
    auto meets = [&](const SpawnCriterion& sc, float reach, float x, float z, float& measured) {
        // FIRST, and before the river lookup below, which it needs nothing
        // from: this is one normalise and one fbm where that is a bin walk.
        if (sc.check == SPAWN_FAR_FROM_WALL) {
            if (w.r_wall_m <= 0.0f) { measured = 1.0e9f; return true; }  // no ring to be near
            const float rm = std::sqrt(x * x + z * z);
            const float rw = wall_ring_radius(x, z, rm, wall_params(w, table));
            measured = rm > rw ? rm - rw : rw - rm;
            return measured >= sc.within_m;
        }
        const float within = sc.within_m > 0.0f ? sc.within_m : reach;
        // v48: near_shore, the SEA's edge only. It was near_shore_or_river,
        // and near_river (clay on a bank, depth for a waterwheel) is gone:
        // layer 5's channels are dry valleys and hold no water.
        if (sc.check == SPAWN_NEAR_SHORE) {
            measured = shore_distance(x, z, within);
            return measured <= within;
        }
        if (sc.check == SPAWN_NEAR_ORE_KIND) {
            measured = ore_distance(sc.kind_index, x, z);
            return measured <= within;
        }
        if (sc.check == SPAWN_NEAR_SITE_KIND) {
            measured = site_distance(sc.kind_index, x, z);
            return measured <= within;
        }
        // v54: along sixteen straight lines, the nearest of a named biome (half
        // the blend or more) that is reached without leaving the land -- a
        // straight walk, which is stronger than "on the same landmass": the
        // seed this came from had forest on its island, 2.4 km round a bay.
        // Any of it nearer than min_m, over water too, and the point fails.
        if (sc.check == SPAWN_NEAR_BIOME) {
            const float step = 40.0f;
            float best = 3.4e38f;
            for (int k = 0; k < 16; ++k) {
                const int a = k / 2;
                float ux = rx[a], uz = rz[a];
                if (k & 1) {
                    ux = ux + rx[(a + 1) % 8];
                    uz = uz + rz[(a + 1) % 8];
                    const float inv = 1.0f / std::sqrt(ux * ux + uz * uz);
                    ux = ux * inv; uz = uz * inv;
                }
                bool dry = true;
                for (float t = step; t <= within; t += step) {
                    const float px = x + ux * t, pz = z + uz * t;
                    if (dry && !land_mask(px, pz)) dry = false;
                    if (!dry && t > sc.min_m) break;
                    if (calm_weight(w, wp, sc.kind_index, px, pz) < 0.5f) continue;
                    if (t <= sc.min_m) { measured = t; return false; }
                    if (t < best) best = t;
                    break;
                }
            }
            measured = best < 3.0e38f ? best : -1.0f;
            return measured >= 0.0f;
        }
        measured = 0.0f;
        return landmass_at(w, comp, x, z) >= 0;
    };

    // --- the bearing --------------------------------------------------------
    // A DIRECTION, not an angle: rejection sampling on the unit disc,
    // normalised with sqrt. Invariant 9's own recipe, used here for invariant
    // 9's own reason even though it does not formally reach this far.
    float bx = 1.0f, bz = 0.0f;
    {
        uint32_t h = w.s_spawn;
        for (int t = 0; t < 64; ++t) {
            const float ux = tree_unit(h) * 2.0f - 1.0f;
            h = h * 1664525u + 1013904223u;
            const float uz = tree_unit(h) * 2.0f - 1.0f;
            h = h * 1664525u + 1013904223u;
            const float q = ux * ux + uz * uz;
            if (q > 0.05f && q <= 1.0f) {
                const float inv = 1.0f / std::sqrt(q);
                bx = ux * inv; bz = uz * inv;
                break;
            }
        }
    }
    out.dirx = bx; out.dirz = bz;

    // The band a start may sit in: outside the ring, inside the land's edge.
    const float r_lo = (w.r_wall_m > 0.0f ? w.r_wall_m + 0.5f * table.wall.width_m + kWallClear
                                          : 0.0f);
    // ADR-021 decision 2: a central start. The sweep already runs OUTWARD
    // from r_lo (0 with no ring), so the band is only its far end.
    // A share of where the LAND ends, which is not the disc's rim since v38.
    const float r_hi = st.band > 0.0f ? st.band * wp.r_land * wp.land_radius : 0.9f * wp.land_radius;

    // v27 marched every candidate out to its own shore, which made sense
    // when the start was at the rim walking inward and pushed a central
    // start to the band's edge (seed 0: 2.11 km of a 2.13 km band). Removed
    // in v36 with its flag: the start is the first candidate the outward
    // sweep finds that meets the criteria.

    // One sweep, at one rung of the relax ladder. Bearings outward from the
    // seed's own, alternating sides, and radii across the band; the first
    // point that passes everything wins.
    // The order the criteria are TESTED in: a lookup first, a list scan next,
    // a march last.
    std::vector<size_t> order;
    {
        // What each check costs, so the sweep pays for the dear ones only
        // on candidates the cheap ones already let through. far_from_wall is
        // a 1: one fbm, dearer than a lookup and far cheaper than an ore
        // scan -- and it rejects hard, which is where a cheap test earns
        // most.
        const int cost[SPAWN_CHECK_COUNT] = {2, 0, 3, 1, 0, 1, 1};
        for (size_t c = 0; c < st.require.size() && c < 8; ++c) order.push_back(c);
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            const int ca = cost[st.require[a].check], cb = cost[st.require[b].check];
            return ca != cb ? ca < cb : a < b;
        });
    }

    // ONE sweep collects the candidates, in bearing order; the relax ladder
    // then walks that list. passes() does not depend on which rung we are on,
    // so sweeping again per rung re-evaluated the same ten field calls per
    // point four times over -- 1.5 M points and seven seconds a seed.
    //
    // The list is CAPPED, and the cap is an approximation stated out loud: a
    // criterion met only by the 4097th candidate in bearing order is missed.
    // In exchange the cost is bounded by how fast candidates are found rather
    // than by the size of the disc.
    const size_t kMaxCandidates = 4096;
    std::vector<float> cand_x, cand_z, cand_g;

    // Rung 0 is tested AS THE SWEEP RUNS, which is both faster and more
    // faithful to "the first candidate in bearing order that meets all of
    // them": collecting 4096 first and testing after gives the same answer
    // and pays for every candidate even when the first one wins. Measured,
    // the collection is the whole cost -- passes() is ten field evaluations
    // and runs on every land point until the cap is reached.
    bool have_rung0 = false;
    std::vector<char> want0(st.require.size(), 1);
    if (st.present && !st.require.empty()) {
        for (size_t c = 0; c < st.require.size(); ++c)
            if (st.require[c].check == SPAWN_NEAR_ORE_KIND)
                build_ores(st.require[c].kind_index, r_lo, r_hi);
        have_rung0 = true;
    }
    auto try_criteria = [&](const std::vector<SpawnCriterion>& req, float reach,
                            const std::vector<char>& want, bool count_fail,
                            float x, float z, float g) {
        bool all = true;
        float meas[8] = {-1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f};
        bool  hit[8]  = {false, false, false, false, false, false, false, false};
        // CHEAPEST FIRST, and short-circuit. The data's order is what the
        // player is told; which order they are TESTED in is the engine's
        // business, and an ore scan ahead of a river lookup pays for the dear
        // one on every candidate.
        for (size_t oc = 0; oc < order.size(); ++oc) {
            const size_t c = order[oc];
            if (!want[c]) continue;
            hit[c] = meets(req[c], reach, x, z, meas[c]);
            if (!hit[c]) {
                all = false;
                // WHICH criterion binds, over every candidate: without it a
                // failing seed reports a row of unevaluated -1s and says
                // nothing about why.
                if (count_fail && c < 8) ++out.failed[c];
                break;
            }
        }
        if (!all) return false;
        out.x = x; out.z = z; out.ground = g;
        out.weight = calm_weight(w, wp, calm, x, z);
        for (int c = 0; c < 8; ++c) { out.met[c] = hit[c]; out.measured[c] = meas[c]; }
        return true;
    };

    {
        float px = bx, pz = bz;   // rotating one way ...
        float qx = bx, qz = bz;   // ... and the other
        const float arc = kStep / ((r_lo + r_hi) * 0.5f);   // one grid step of arc
        const int kMaxBearings = static_cast<int>(3.14159265f / arc) + 1;
        for (int b = 0; b <= kMaxBearings && cand_x.size() < kMaxCandidates; ++b) {
            for (int side = 0; side < (b == 0 ? 1 : 2); ++side) {
                const float dx = side == 0 ? px : qx, dz = side == 0 ? pz : qz;
                for (float r = r_lo; r <= r_hi; r += kStep) {
                    float x = dx * r, z = dz * r;
                    ++out.tested;
                    // Most of the band is sea and passes() costs ten full
                    // field evaluations. Layer 0 rejects a sea point for one
                    // noise stack, and it is the same definition of land the
                    // cell records and the quotas use.
                    if (!land_mask(x, z)) continue;
                    float g = 0.0f;
                    if (!passes(x, z, g)) continue;
                    if (have_rung0 && try_criteria(st.require, st.reach_m, want0, true, x, z, g)) {
                        out.strict = true;
                        out.relax_used = 0;
                        out.candidates = static_cast<int>(cand_x.size()) + 1;
                        return out;
                    }
                    cand_x.push_back(x); cand_z.push_back(z); cand_g.push_back(g);
                    if (cand_x.size() >= kMaxCandidates) break;
                }
                if (cand_x.size() >= kMaxCandidates) break;
            }
            // Rotate both bearings one grid step of arc, renormalising with
            // sqrt so neither drifts off the unit circle.
            {
                const float nx = px - pz * arc, nz = pz + px * arc;
                const float inv = 1.0f / std::sqrt(nx * nx + nz * nz);
                px = nx * inv; pz = nz * inv;
            }
            {
                const float nx = qx + qz * arc, nz = qz - qx * arc;
                const float inv = 1.0f / std::sqrt(nx * nx + nz * nz);
                qx = nx * inv; qz = nz * inv;
            }
        }
    }
    out.candidates = static_cast<int>(cand_x.size());

    if (st.present && !st.require.empty() && !cand_x.empty()) {
        std::vector<char> want(st.require.size(), 1);
        std::vector<SpawnCriterion> req = st.require;
        float reach = st.reach_m;
        for (size_t step = 1; step <= st.relax.size(); ++step) {
            {
                const SpawnRelaxStep& rs = st.relax[step - 1];
                if (rs.verb == RELAX_SET_REACH) reach = rs.to;
                else if (rs.verb == RELAX_SET_WITHIN) req[static_cast<size_t>(rs.index)].within_m = rs.to;
                else want[static_cast<size_t>(rs.index)] = 0;
            }
            for (size_t m = 0; m < cand_x.size(); ++m) {
                if (!try_criteria(req, reach, want, false, cand_x[m], cand_z[m], cand_g[m])) continue;
                out.strict = false;
                out.relax_used = static_cast<int>(step);
                return out;
            }
        }
        out.relaxed_out = true;
        out.relax_used = static_cast<int>(st.relax.size()) + 1;
    }

    // Past the last rung, the old rule: the passing point nearest the rim
    // (or the centre, with the field the other way up), and the driest,
    // calmest point found if nothing passes at all.
    float best_d2 = 3.4e38f;
    bool  found = false;
    float fb_w = -1.0f, fb_d2 = 3.4e38f;
    const int kmax = static_cast<int>(R / kStep);
    const int kstart = wp.danger_invert ? static_cast<int>(0.9f * R / kStep) : 0;
    const int kstep_dir = wp.danger_invert ? -1 : 1;
    for (int kk = 0; kk <= kmax; ++kk) {
        const int k = wp.danger_invert ? kstart + kstep_dir * kk : kk;
        if (k < 0) break;
        const float inner = static_cast<float>(k) * kStep;
        if (found && wp.danger_invert) break;
        if (found && !wp.danger_invert && inner * inner > best_d2) break;
        for (int j = -k; j <= k; ++j) {
            for (int i = -k; i <= k; ++i) {
                if (i != -k && i != k && j != -k && j != k) continue;   // the ring only
                const float x = static_cast<float>(i) * kStep;
                const float z = static_cast<float>(j) * kStep;
                const float d2 = x * x + z * z;
                if (d2 > 0.9f * 0.9f * R * R) continue;
                if (!wp.danger_invert && d2 >= best_d2) continue;
                if (wp.danger_invert && found && d2 <= best_d2) continue;
                float g = 0.0f;
                if (passes(x, z, g)) {
                    best_d2 = d2; found = true;
                    out.x = x; out.z = z; out.ground = g; out.strict = !st.present;
                    out.weight = calm_weight(w, wp, calm, x, z);
                } else if (!found) {
                    const float cw = calm_weight(w, wp, calm, x, z);
                    if (cw > fb_w || (cw == fb_w && d2 < fb_d2)) {
                        const float h = height_at(x, z);
                        if (h >= sea + kDry) {
                            fb_w = cw; fb_d2 = d2;
                            out.x = x; out.z = z; out.ground = h; out.weight = cw;
                        }
                    }
                }
            }
        }
    }
    return out;
}

}  // namespace worldgen
