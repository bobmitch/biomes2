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
    const float cont = layer0_shape(l0n.n + w.l0.land_offset, r, w.l0.centre_floor, w.l0.centre_radius, w.l0.dome_amp, w.l0.edge_drop);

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

    float h[4] = {0.0f, 0.0f, 0.0f, 0.0f};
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
        h[k] = layer4_profile(x, z, wp.biome_freq, profile_of(a), w.s_height, voxel)
             + a.detail_amp * dn + a.detail_fine_amp * dnf;
        wt[k] = wk;
    }

    const float blended = layer4_blend(h[0], wt[0], h[1], wt[1], h[2], wt[2], h[3], wt[3], wall);
    return layer4_height_shelf(cont, wp.continent_scale, blended, wp.sea_level,
                               w.l0.shelf_depth, layer0_shelf_width(w.l0, l0n.regime));
}

float still_water_depth(const SeedWorld& w, const WorldParams& wp, float x, float z, float r) {
    const Layer0Noise l0n = layer0_noise(x, z, w.l0, 0.0f);
    const float cont = layer0_shape(l0n.n + w.l0.land_offset, r, w.l0.centre_floor, w.l0.centre_radius, w.l0.dome_amp, w.l0.edge_drop);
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
        else if (k == "land_cell_share") p.land_cell_share = v;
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
    Layer0Params p;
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
    // The regime is evaluated only if something reads it; off, the mask is
    // today's bit for bit.
    p.regime_on = (p.regime_mean != 0.0f || p.regime_amp != 0.0f || p.fine_regime != 0.0f ||
                   (p.shelf_width > 0.0f && p.shelf_regime != 0.0f)) ? 1 : 0;
    p.seed = feature_seed(world_seed, FEATURE_CONTINENT);
    p.seed_fine = feature_seed(world_seed, FEATURE_CONTINENT_FINE);
    p.seed_regime = feature_seed(world_seed, FEATURE_REGIME);
    return p;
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
        for (int o = -3; o <= 3; ++o) {
            const float rm = w.r_wall_m + static_cast<float>(o) * (reach / 2.0f);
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
            if (r > 1.0f) continue;
            nn.push_back(layer0_noise(x, z, l0, 0.0f).n);
            rr.push_back(r);
        }
    }
    const long long disc = static_cast<long long>(nn.size());
    auto land_at = [&](float off) {
        long long land = 0;
        for (size_t k = 0; k < nn.size(); ++k) {
            if (layer0_shape(nn[k] + off, rr[k], l0.centre_floor, l0.centre_radius, l0.dome_amp, l0.edge_drop) > wp.sea_level) ++land;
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
float terrain_height(const SeedWorld& w, const WorldParams& wp,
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
    // ADR-015 decision 3, last of all: the ring. After the river carve for
    // the reason the carve comes after the base -- layer 5 traces its
    // drainage on the finished heightfield, and a wall inside that
    // heightfield turns the whole interior into one filled basin at crest
    // height. Traced first and walled after, the ring dams what it crosses
    // and layer 5 keeps "descends and reaches the sea" by construction.
    // After the flat sites too, so a pad cannot cut a notch through it.
    if (w.wall_crest_m > 0.0f) {
        const WallTable& wt = table.wall;
        h = wall_apply(h, r * wp.radius, w.r_wall_m, 0.5f * wt.width_m,
                       wt.taper, w.wall_crest_m);
    }
    return h;
}

bool wall_near(const SeedWorld& w, const ArchetypeTable& table, float x, float z, float margin) {
    if (w.r_wall_m <= 0.0f || !table.wall.present) return false;
    const float r_m = std::sqrt(x * x + z * z);
    const float d = r_m > w.r_wall_m ? r_m - w.r_wall_m : w.r_wall_m - r_m;
    return d < 0.5f * table.wall.width_m + margin;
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

// Layer 6. The per-biome cave and overhang parameters are blended across the
// nearest cells, the same weights layer 4 uses for heights.
//
// Blending these is safe where blending octave counts would not be: they are
// strength multipliers on a shared noise field, not parameters that change
// what the noise looks like. A biome boundary with a step in cave density
// would read as tunnels stopping dead at an invisible line.
float terrain_density(const SeedWorld& w, const WorldParams& wp,
                      const ArchetypeTable& table, float x, float y, float z, float voxel) {
    const float r = std::sqrt(x * x + z * z) / wp.radius;
    const float h = terrain_height(w, wp, table, x, z, r, voxel);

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
        p.cave_density      = p.cave_density      + wt * a.cave_density;
        p.cave_depth_min    = p.cave_depth_min    + wt * a.cave_depth_min;
        p.cave_depth_max    = p.cave_depth_max    + wt * a.cave_depth_max;
        wsum = wsum + wt;
    }
    const float div = blend_divisor(wsum, wall);
    if (div > 0.0f) {
        const float inv = 1.0f / div;
        p.overhang_strength = p.overhang_strength * inv;
        p.cave_density      = p.cave_density * inv;
        p.cave_depth_min    = p.cave_depth_min * inv;
        p.cave_depth_max    = p.cave_depth_max * inv;
    }

    float d = layer6_density(x, y, z, h, p, wp.overhang_freq, wp.overhang_scale,
                             wp.cave_freq, wp.cave_carve, w.s_overhang, w.s_cave, voxel);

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
    if (flat_site_at(w, x, z, table.flats.tree_clear) >= 0) TREE_NO(TREE_FLAT);
    if (wall_near(w, table, x, z, table.flats.tree_clear)) TREE_NO(TREE_FLAT);
    // A cave mouth is kept clear like a glade (counted with them): a tree in
    // the bowl hid it, and a meadows mouth is meant to be seen from afar.
    if (cave_mouth_near(w, x, z, 4.0f)) TREE_NO(TREE_FLAT);

    // The ground. Shore, slope and river first: they need only heights.
    const float r = std::sqrt(x * x + z * z) / wp.radius;
    const float h = terrain_height(w, wp, table, x, z, r);
    if (h < table.sea_level + tt.shore) TREE_NO(TREE_SHORE);
    const float e = 0.5f * tt.cell;
    const float hx = terrain_height(w, wp, table, x + e, z, r) - terrain_height(w, wp, table, x - e, z, r);
    const float hz = terrain_height(w, wp, table, x, z + e, r) - terrain_height(w, wp, table, x, z - e, r);
    const float slope2 = (hx * hx + hz * hz) / (4.0f * e * e);
    if (slope2 > tt.max_slope * tt.max_slope) TREE_NO(TREE_SLOPE);
    float rw = 0.0f, rd = 0.0f;
    // Two statements, not one. `nearest_river(...) < rw + 1.0f` reads rw in
    // the same expression as the call that writes it, and C++ leaves that
    // order unspecified: MSVC read rw first (still 0, so almost nothing was
    // ever rejected) and GCC called first (the real width). v12 grew 95
    // trees in a tile on Windows and 42 on Linux from this line alone.
    const float river_d = nearest_river(w, wp, x, z, rw, rd);
    if (river_d < rw + 1.0f) TREE_NO(TREE_RIVER);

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
    out.height = (sp.height_min + (sp.height_max - sp.height_min) * u_h) * stunt;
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
        const float patch = tree_patch(x, z, rt.patch_freq, a.rock_cover, rt.patch_edge, w.s_rock_patch);
        density = density + bw[k] * d * patch;
    }
    if (density <= 0.0f) ROCK_NO(ROCK_CLEARING);
    if (tree_unit(tree_hash(i, j, w.s_rocks, k0 + 2u)) >= density) ROCK_NO(ROCK_ROLL);

    // Sizes skewed to the small end: a cube of a uniform.
    const float u_s = tree_unit(tree_hash(i, j, w.s_rocks, k0 + 3u));
    const float size = rc.size_min + (rc.size_max - rc.size_min) * (u_s * u_s * u_s);
    const float rad = 0.45f * size;

    if (flat_site_at(w, x, z, table.flats.tree_clear + rad) >= 0) ROCK_NO(ROCK_FLAT);
    if (wall_near(w, table, x, z, table.flats.tree_clear + rad)) ROCK_NO(ROCK_FLAT);
    if (cave_mouth_near(w, x, z, 2.0f + rad)) ROCK_NO(ROCK_FLAT);
    const float r = std::sqrt(x * x + z * z) / wp.radius;
    const float h = terrain_height(w, wp, table, x, z, r);
    if (h < table.sea_level + rt.shore) ROCK_NO(ROCK_SHORE);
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
    float rw = 0.0f, rd = 0.0f;
    // Two statements: see the river exclusion in tree_at_cell.
    const float river_d = nearest_river(w, wp, x, z, rw, rd);
    if (river_d < rw + rad + 1.0f) ROCK_NO(ROCK_RIVER);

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
    if (flat_site_at(w, cx, cz, table.flats.tree_clear + sp.patch_radius) >= 0) FORAGE_NO(FORAGE_CLEAR);
    if (wall_near(w, table, cx, cz, table.flats.tree_clear + sp.patch_radius)) FORAGE_NO(FORAGE_CLEAR);
    if (cave_mouth_near(w, cx, cz, 4.0f + sp.patch_radius)) FORAGE_NO(FORAGE_CLEAR);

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
    float rw = 0.0f, rd = 0.0f;
    // Two statements: see the river exclusion in tree_at_cell.
    const float river_d = nearest_river(w, wp, cx, cz, rw, rd);
    if (river_d < rw + sp.patch_radius + 1.0f) FORAGE_NO(FORAGE_RIVER);

    // What a plant must keep clear of, gathered once for the patch: every
    // trunk and rock whose footprint can reach it. Trees and rocks are
    // pinned; a plant gives way.
    // A trunk keeps 1.4 m: its root flare spreads to about twice its radius
    // at the ground, and its roots further (engine/trees, root_flare).
    const float kTrunkClear = 1.4f;
    const float reach = sp.patch_radius + kTrunkClear + 0.2f;
    std::vector<float> clear;   // x, z, radius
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
    }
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
    const int   G = wp.river_grid;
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
        if (filled[p] > filled[k]) ++w.river_ascending;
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
                        !wall_near(w, table, ccx, ccz, 0.0f))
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
                    // Two statements: see the river exclusion in tree_at_cell.
                    float rw = 0.0f, rd = 0.0f;
                    const float river_d = nearest_river(w, wp, x, z, rw, rd);
                    if (river_d < rw + ct.river_clear + a.cave_mouth[1]) { ++why[4]; continue; }
                    if (flat_site_at(w, x, z, a.cave_mouth[1] + 5.0f) >= 0) { ++why[5]; continue; }
                    if (wall_near(w, table, x, z, a.cave_mouth[1] + 5.0f)) { ++why[5]; continue; }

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
    const uint32_t s_dang = w.s_dang, s_wx = w.s_wx, s_wz = w.s_wz;

    // Layer 0 first: the knee moves the offset, and everything from the
    // raster (layers 2 and 3) down reads the result.
    w.l0 = make_layer0(wp, world_seed);
    if (wp.knee) {
        apply_land_knee(w.l0, wp, w.knee_raw_land, w.knee_land, w.knee_ms);
    }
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

    double disc_area = 0.0, land_area = 0.0;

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
            acc_total[ci] += sample_area;
            acc_x[ci] += x;
            acc_z[ci] += z;

            const float h = layer0_height(x, z, rr, w.l0);
            if (rr > 0.95f && h > w.max_h_outer) w.max_h_outer = h;
            if (h > wp.sea_level) {
                acc_land[ci] += sample_area;
                land_area += sample_area;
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

    w.land_fraction = disc_area > 0.0 ? static_cast<float>(land_area / disc_area) : 0.0f;
    if (!wp.knee) { w.knee_raw_land = w.land_fraction; w.knee_land = w.land_fraction; }

    // Build cell records from the rasterised truth.
    w.cells.resize(n);
    std::vector<CellRecord>& cells = w.cells;
    for (int i = 0; i < n; ++i) {
        CellRecord& c = cells[i];
        c.total_area = static_cast<float>(acc_total[i]);
        c.land_area  = static_cast<float>(acc_land[i]);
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
            if (a.centre_radius > 0.0f || a.tier <= 0 || a.tier > table.wall.outside_tier) continue;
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
    return w;
}

// --- layer 5b: flat sites -----------------------------------------------------
// One candidate per cell, a pure function of the cell like a tree: jitter,
// keep roll, radius. Kept only where the land is already gentle -- the pad
// levels the last metre or two, it does not cut a terrace into a hillside --
// dry, and clear of every channel. The level is the mean of the pad's own
// heights, so cut and fill balance.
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

            // Clear of every channel, edge to edge. Two statements: see the
            // river exclusion in tree_at_cell.
            float rw = 0.0f, rd = 0.0f;
            const float river_d = nearest_river(w, wp, x, z, rw, rd);
            if (river_d < rw + outer + ft.river_clear) continue;
            // ADR-015: and clear of the ring, the same way and for the same
            // reason. river_clear rather than a knob of its own: it is the
            // same question -- how far a pad's eased shoulder must stay from
            // something that cuts the ground -- and two numbers for one rule
            // is how they drift apart. The gate has to be here rather than in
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

namespace {

// The calmest biome's share of the blend at a point; several of its cells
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
        float rw = 0.0f, rd = 0.0f;
        const float dr = nearest_river(w, wp, x, z, rw, rd);
        if (dr < rw + 10.0f) return false;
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
    // ground drops under sea level. Only asked when no river is near, since
    // near_shore_or_river is satisfied by either and the river is a lookup.
    // The nearest river WITHIN a radius, walking as many river bins as that
    // radius covers.
    //
    // nearest_river cannot answer this and silently says "no river" when
    // asked: it searches the 3 x 3 bins round the point, which at a 256-wide
    // grid over 20 km is about 234 m, and returns 3e38 beyond that. It is
    // built for the CARVE, where only segments that could touch the sample
    // matter. Using it for "is there a river within 400 m" made the criterion
    // fail identically at reach 400, 800, 1500 and 3000 -- four sweeps that
    // read the same to the digit, which is what said the distance was not
    // what was being tested.
    auto river_within = [&](float x, float z, float max_r, float& out_w, float& out_d) {
        (void)max_r;
        out_w = 0.0f; out_d = 0.0f;
        float best = 3.4e38f;
        // THE WHOLE LIST, not the bin grid. A seed has about a hundred river
        // segments, so the scan is a hundred distances; walking the bins a
        // 3 km radius covers is 78 x 78 of them, and at 4096 candidates and
        // three criteria that came to 25 million bin visits -- 700 ms of the
        // 705 ms a seed. The bin grid exists for the per-sample CARVE, where
        // a hundred segments is not affordable and 3 x 3 bins is.
        for (size_t m = 0; m < w.rivers.size(); ++m) {
            const SeedWorld::RiverSeg& sg = w.rivers[m];
            const float dd = river_segment_distance(x, z, sg.ax, sg.az, sg.bx, sg.bz);
            if (dd < best) { best = dd; out_w = sg.width; out_d = sg.depth; }
        }
        return best;
    };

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
    // ... and the nearest site. PHASE 2 FAKES THIS ONE TOO: satyr_shrine is
    // any layer-5b FLAT SITE until the sites layer lands.
    auto site_distance = [&](float x, float z) {
        float best = 3.4e38f;
        const int home = landmass_at(w, comp, x, z);
        for (size_t m = 0; m < w.flats.size(); ++m) {
            const float dx = w.flats[m].x - x, dz = w.flats[m].z - z;
            const float dd = std::sqrt(dx * dx + dz * dz);
            if (dd < best && landmass_at(w, comp, w.flats[m].x, w.flats[m].z) == home) best = dd;
        }
        return best;
    };
    // One criterion at a point. `measured` is what it found, for the report.
    auto meets = [&](const SpawnCriterion& sc, float reach, float x, float z, float& measured) {
        const float within = sc.within_m > 0.0f ? sc.within_m : reach;
        float rw = 0.0f, rd = 0.0f;
        const float dr = river_within(x, z, within, rw, rd);
        if (sc.check == SPAWN_NEAR_SHORE_OR_RIVER) {
            if (dr <= within) { measured = dr; return true; }
            measured = shore_distance(x, z, within);
            return measured <= within;
        }
        if (sc.check == SPAWN_NEAR_RIVER) {
            measured = dr;
            if (dr > within) return false;
            if (sc.min_depth_m > 0.0f && rd < sc.min_depth_m) return false;
            // `bank` wants the bank rather than the water: outside the
            // channel, which the spawn always is (passes() keeps 10 m clear
            // of one), so it is the clearance that matters.
            if (sc.bank && dr < rw) return false;
            return true;
        }
        if (sc.check == SPAWN_NEAR_ORE_KIND) {
            measured = ore_distance(sc.kind_index, x, z);
            return measured <= within;
        }
        if (sc.check == SPAWN_NEAR_SITE_KIND) {
            measured = site_distance(x, z);
            return measured <= within;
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
    const float r_hi = 0.9f * R;

    // One sweep, at one rung of the relax ladder. Bearings outward from the
    // seed's own, alternating sides, and radii across the band; the first
    // point that passes everything wins.
    // The order the criteria are TESTED in: a lookup first, a list scan next,
    // a march last.
    std::vector<size_t> order;
    {
        const int cost[SPAWN_CHECK_COUNT] = {2, 0, 3, 1, 0};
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
                    const float x = dx * r, z = dz * r;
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
