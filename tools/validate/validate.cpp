// ---------------------------------------------------------------------------
// Validation harness and CI gate. It builds N worlds with the generator in
// worldgen/, asserts every property the design doc asks for, pins the result
// against golden hashes, and exits non-zero on any failure.
//
// Nothing here generates terrain. Everything upstream of the golden hash is
// in worldgen/world.h; what is left is measurement, rendering and reporting.
// That boundary is deliberate: the metrics legitimately use atan and cos/sin,
// which CLAUDE.md invariant 9 forbids on the other side of it.
// ---------------------------------------------------------------------------
#include "worldgen/world.h"
#include "worldgen/assign/json_lite.h"
#include "tools/shared/render.h"
#include "tools/shared/land_solve.h"
#include "tools/shared/reach.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include <cstdio>
#include <cstring>
#include <numeric>
#include <string>
#include <thread>
#include <vector>

#include "worldgen/generator_version.h"

using namespace worldgen;
using namespace view;

// The spawn landmass must hold at least this many cells to be worth starting
// a game on: about two mean biome patches (7.6 cells, README section 7). It
// catches a world that spawns the player on a bare rock and nothing else --
// in particular it does NOT require a mainland, because island starts are a
// designed outcome and the design doc asks for island clusters outright.
static const int kHomeMinCells = 16;

// Land fraction: the MEAN over seeds within 2 points of this, and every seed
// in [kLandSeedMin, 45%]. v18's layer 0 measured 29.4%, seeds 25.5-33.3%,
// over 200 seeds (32% and 26% through v17). v51 takes it to 27% (a more
// archipelagic world, after ADR-022 was played), seeds about 2.5 points
// lower with it, so the floor moves the same way.
static const float kLandMeanTarget = 0.27f;
static const float kLandSeedMin = 0.23f;

// --- per-seed evaluation ---------------------------------------------------
struct SeedResult {
    int   cells = 0, land_cells = 0;
    float land_fraction = 0.0f;
    float max_quota_err = 0.0f;   // max |relative error| over biomes
    int   worst_quota_biome = -1; // ... and which row it was, and which way
    float worst_quota_signed = 0.0f;
    float spearman = 0.0f;
    // v52: the mix round the START, over land cells within 2 km of it: their
    // land, the calmest biome's share of it, and that of tiers 3 and up.
    double start_land = 0.0, start_calm = 0.0, start_far = 0.0;
    int   missing_biomes = 0;
    int   relaxed = 0, overflow = 0;
    int   adj_violations = 0;   // against the authored adjacency_forbid rules
    float mean_candidates = 0.0f;
    // --- A3 checks ---
    float max_h_outer = 0.0f;   // edge taper: highest sample past r = 0.95
    float rim_height = 0.0f;    // highest layer-0 sample on the r = 1 ring
    bool  taper_ok = false;     // both of those below sea level
    // Islandness. These are MEASURED and printed; only the degeneracy guard
    // below is asserted. See tools/validate/README.md section 8 for why the
    // old >= 75% foot-connectivity assertion was retired.
    // --- ADR-015 phase 1 ---
    float centre_share = 0.0f;  // the geometric row's share of land (a reading)
    // ADR-015 decision 4: the spawn, as the criteria search found it.
    bool  spawn_strict = false;     // every criterion met, no relax step used
    bool  spawn_relaxed_out = false; // past the last rung: the old rule picked it
    int   spawn_relax = 0;
    int   spawn_fail_worst = -1;    // the criterion that bound most often
    float spawn_dist = 0.0f;
    float r_wall = 0.0f;        // this seed's solved ring, normalised
    float wall_outside = 0.0f;  // share of land outside it
    float wall_pocket = 0.0f;   // of that, the share NOT in an outside tier
    float wall_target = 0.0f;   // what the solve aimed for
    int   wall_tier_breaks = 0; // outside-tier land cells inside the ring: must be 0
    int   wall_gaps = 0;        // places round the ring the crest fails to clear
    float wall_worst_rise = 0.0f;   // the least it cleared the ground by, metres
    float wall_worst_abs = 0.0f;    // ... and sea level
    float face_lod = 0.0f;      // v29: worst LOD disagreement on the ring's FACE, voxels
    int   face_probes = 0;      // how many points of the face it got to measure
    // v30: the talus apron, measured as terrain_height minus the same height
    // with the ring not applied -- which outside the foot IS the apron, since
    // wall_lift leaves the ground alone there.
    float talus_rise  = 0.0f;   // the tallest the apron stands, metres
    float talus_grade = 0.0f;   // the steepest the GROUND is on it, rise/run
    float talus_lod   = 0.0f;   // worst LOD disagreement on it, voxels
    float talus_bump  = 0.0f;   // the worst it climbs OUTWARD, metres
    int   talus_probes = 0;
    float home_share = 0.0f;    // share of land cells on the spawn landmass
    int   home_cells = 0;       // cells on the spawn landmass
    int   landmasses = 0;       // connected land components on the cell graph
    // ADR-021 phase 2: islandness BY RING. Five bands of equal area out to
    // where land ends (t = (r / (r_land x land_radius))^2 in fifths, which is
    // how the danger rings are laid out before the wobble): land cells, cells,
    // and the summed
    // size of the landmass each land cell is on, as a share of all land.
    int   ring_land[5] = {0, 0, 0, 0, 0};
    int   ring_cells[5] = {0, 0, 0, 0, 0};
    float ring_mass[5] = {0, 0, 0, 0, 0};
    bool  boat_all_biomes = false;
    // Layer 0 prototype readings (docs/worldgen-design.md, "Layer 0,
    // proposed"). Printed, never asserted: the reach is never aimed.
    float raw_land = 0.0f, knee_land = 0.0f, knee_ms = 0.0f;  // the knee's grid
    float reach_share = 0.0f;   // land reached on foot from find_spawn
    int   reach_biomes = 0;     // biomes on it
    int   biomes_present = 0;
    float shelf_km2 = 0.0f;     // water under 0.85 m
    float regime_size = 0.0f, regime_mean = 0.0f, regime_amp = 0.0f;   // this seed's draws
    int   spawn_cell = -1;
    bool  spawn_coastal = false;
    bool  spawn_calmest = false;
    float slope_gentle = 1.0f;  // share of land under 30 degrees
    // ADR-021 decision 4 (revised): the mountains.
    bool  mt_on = false;
    int   mt_parents = 0, mt_count = 0, mt_candidates = 0, mt_true = -1, mt_true_quad = -1;
    int   mt_near_spawn = 0;          // massifs (not satellites) whose centre is within 5 km of the start
    float mt_cand_prom_min = 0.0f;    // the smallest boss candidate's measured prominence, metres
    float mt_prom_max = 0.0f, mt_prom_min = 1.0e9f;
    float mt_lod = 0.0f;              // worst LOD disagreement over the massifs, voxels
    float mt_cliff = 0.0f;            // share of mountain-row ground over 50 degrees
    float mt_share = 0.0f;            // the mountain row's share of land
    float lod_worst = 0.0f;     // worst |h(LOD) - h(0)| as a multiple of that voxel
    float lod_x = 0.0f, lod_z = 0.0f, lod_voxel = 0.0f;   // where, for the report
    int   adj_a = -1, adj_b = -1;   // the first authored adjacency pair broken
    float seam_h = 0.0f;        // worst heightfield STEP where the nearest-4 cell set changes
    float seam_t = 0.0f;        // the same for the layer-6 3D term
    int   seam_crossings = 0;   // places measured
    int   cover_dry = 0;        // dry-land samples tested for a land cell in reach
    int   cover_bare = 0;       // ... with no land cell among the blend's four
    float cave_fraction = 0.0f;   // subsurface samples that are air
    float overhang_cols = 0.0f;   // land columns whose surface is crossed twice or more
    int   entrance_trunks = 0;      // shafts that reached cave air
    int   entrance_segs = 0;        // every segment, branches included
    int   entrance_mouth_sealed = 0;
    int   entrance_pinched = 0;     // sampled shaft segments still solid inside
    float entrance_reach = 0.0f;    // mean metres down to the cave it found
    // Placed caves (layer 7 since v19): per biome, candidate cells on its dry
    // land and how many hold a cave; caves built.
    std::vector<int> cave_cells, cave_filled, cave_count;
    int   caves_built = 0;
    int   caves_breached = 0;   // run out of the rock past the mouth
    float seam_tx = 0.0f, seam_ty = 0.0f, seam_tz = 0.0f;   // where the worst 3D seam step is
    float breach_x = 0.0f, breach_y = 0.0f, breach_z = 0.0f, breach_cover = 0.0f;
    int   river_segments = 0;
    int   river_paths_total = 0, river_paths_to_ocean = 0, river_ascending = 0;
    // Layer 8, sampled: a 32 m square of candidate cells at every land cell's
    // site, counted per biome.
    std::vector<double> tree_count;   // per biome
    std::vector<double> tree_area;    // m^2 sampled per biome
    int   golden_trees = 0;           // trees that went into the hash
    // Layer 9, sampled the same way per class (0 boulders, 1 outcrops).
    std::vector<std::vector<double> > rock_count;  // per kind, then per biome
    std::vector<std::vector<double> > rock_area;
    int   golden_rocks = 0;           // rocks that went into the hash
    int   rocks_unseated = 0;         // pinned rocks whose ground is not air over rock
    // Layer 10, sampled the same way: patches per biome (all species), and
    // the plants in them.
    std::vector<double> forage_count;
    std::vector<double> forage_area;
    double forage_plants = 0.0, forage_patches = 0.0;
    int   golden_forage = 0;          // plants that went into the hash
    int   forage_unseated = 0;        // pinned plants whose ground is not air over rock
    // Layer 5b: flat sites, per biome, and how level they came out.
    std::vector<int> flat_by_biome;
    int   flat_count = 0;
    float flat_worst_pad = 0.0f;      // metres of height range over any pad
    float flat_worst_rim = 0.0f;      // steepest rise over run across any shoulder
    float flat_mean_radius = 0.0f;
    float flat_worst_3d = 0.0f;       // the same pad measured in 3D: the control
    // Layer 11: per kind, and what the sites came out as.
    std::vector<int>   site_by_kind, site_relax, site_on_home;
    std::vector<float> site_nearest_foot;   // metres from spawn, on foot, per kind
    int   site_count = 0;
    int   site_overlaps = 0;        // two stamps on one piece of ground
    int   site_spacing_fails = 0;   // two footprints closer than spacing_m
    int   site_spread_fails = 0;    // two of a kind inside spread_cos, no rung used
    int   site_river_fails = 0;     // a footprint over a channel
    int   site_flat_fails = 0;      // a footprint over a layer-5b pad
    int   site_wet_fails = 0;       // a dry kind's floor under the sea
    int   site_drowned_fails = 0;   // a drowned kind's floor above it
    int   site_shrine_far = 0;      // no shrine within its anchor of the spawn
    int   site_shrine_none = 0;     // ... or none anywhere
    int   site_shrine_offshore = 0; // ... or none on the spawn's own landmass
    int   site_shrine_wild = 0;     // ... or one past twice the anchor
    float site_shrine_m = -1.0f;    // ... and how far the nearest one was
    std::vector<float> site_anchor_d;   // per kind: the nearest to the spawn, -1 unanchored or none
    float site_worst_pad = 0.0f;    // metres of range over any pad or sunken floor
    float site_worst_3d = 0.0f;     // ... and the same measured in 3D, through
                                    // terrain_density, which layer 6 can lump
    int   site_ore_fails = 0;       // tin or meteoric iron outside its site
    std::string site_overlap_pair;  // ... and which two, because a count is not a diagnosis
    float site_lip_m = 0.0f;        // worst metres of ground BELOW a sunken floor
    int   site_lip_n = 0, site_lip_of = 0;
    std::vector<int> site_short_seed;   // per kind: this seed came up short
    uint64_t hash = 0;
    // The same hash, split by layer, computed alongside it: grid (layers 0,
    // 1, 4-6 sampled), biomes (layer 3), entrances (7), trees (8), rocks (9),
    // forage (10). When the
    // gate fails these say WHICH layer moved; on a two-OS split that is the
    // difference between a day of guessing and one CI run.
    uint64_t layer_hash[6] = {0, 0, 0, 0, 0, 0};
    uint64_t river_hash = 0;          // the layer-5 segment buffer, bit-exact
    int      river_count = 0;
    std::string tree_dump;            // the first trees hashed, bit-exact
    std::string tile_dump;            // per hashed tile: tree count and hash
    float mean_patch_cells = 0.0f;
    float mean_patch_km2 = 0.0f;
    std::vector<int>   biome_cells;   // per biome
    std::vector<float> biome_share;   // per biome, share of land area
};

// --- per-seed metrics ------------------------------------------------------
static SeedResult eval_seed(uint64_t world_seed,
                            const WorldParams& wp,
                            const ArchetypeTable& table,
                            const AssignParams& ap) {
    SeedResult out;
    const SeedWorld w = build_world(world_seed, wp, table, ap);

    out.cells         = static_cast<int>(w.pts.size());
    out.land_fraction = w.land_fraction;

    const int n = static_cast<int>(w.cells.size());
    if (n == 0) return out;

    const std::vector<CellRecord>& cells = w.cells;
    const CellGraph&               graph = w.graph;
    const std::vector<int>&        biome = w.biome;
    const AssignStats&             stats = w.stats;

    out.land_cells      = stats.land_cells;
    out.relaxed         = stats.relaxed_cells;
    out.overflow        = stats.overflow_cells;
    out.mean_candidates = stats.mean_candidates;

    // --- metrics ---
    const size_t nb = table.size();
    if (w.spawn_valid) {
        for (int i = 0; i < n; ++i) {
            if (biome[i] < 0) continue;
            const float dx = cells[i].cx - w.spawn.x, dz = cells[i].cz - w.spawn.z;
            if (dx * dx + dz * dz > 2000.0f * 2000.0f) continue;
            out.start_land += cells[i].land_area;
            if (biome[i] == w.spawn.biome) out.start_calm += cells[i].land_area;
            // Not the mountain row: it is placed by geometry, not by danger.
            else if (table[biome[i]].has_quota() && table[biome[i]].tier >= 3) out.start_far += cells[i].land_area;
        }
    }
    std::vector<double> got(nb, 0.0), mean_na(nb, 0.0);
    std::vector<int> count(nb, 0);
    double total_land = 0.0;
    for (int i = 0; i < n; ++i) {
        if (biome[i] < 0) continue;
        got[biome[i]] += cells[i].land_area;
        mean_na[biome[i]] += cells[i].norm_area;
        count[biome[i]] += 1;
        total_land += cells[i].land_area;
    }

    // ADR-015 decision 2: a row placed by GEOMETRY has no quota, and its land
    // is out of the denominator -- layer 3 computes the nine quotas over what
    // is left, so measuring them against all of it would read every one of
    // them short by the Olympus disc's share. It is still asserted PRESENT
    // (count == 0 is a failure for every row), and its area is a reading.
    double quota_land = total_land;
    for (size_t b = 0; b < nb; ++b)
        if (table[b].placed_by_geometry()) quota_land -= got[b];

    out.biome_cells.assign(nb, 0);
    out.biome_share.assign(nb, 0.0f);
    for (size_t b = 0; b < nb; ++b) {
        // ADR-021: a RESERVED row (olympus) has no place in the generated
        // world at all -- a mountain becomes it only when the final boss is
        // triggered -- so it is neither a quota nor required present.
        if (table[b].reserved) continue;
        const bool geometric = table[b].placed_by_geometry();
        const double denom = geometric ? total_land : quota_land;
        const double actual = denom > 0.0 ? got[b] / denom : 0.0;
        out.biome_cells[b] = count[b];
        out.biome_share[b] = static_cast<float>(actual);
        if (count[b] == 0) { out.missing_biomes += 1; }
        else { mean_na[b] /= count[b]; }
        if (geometric) { out.centre_share = static_cast<float>(actual); continue; }
        const double target = table[b].area_fraction;
        const double rel = std::fabs(actual - target) / target;
        if (rel > out.max_quota_err) {
            out.max_quota_err = static_cast<float>(rel);
            // WHICH row misses, and which way. "max 46.9% off target" on its
            // own sends you looking at all nine.
            out.worst_quota_biome = static_cast<int>(b);
            out.worst_quota_signed = static_cast<float>((actual - target) / target);
        }
    }

    // Violations of the adjacency rules actually authored in archetypes.json.
    // The --test-adjacency mode probes a synthetic worst-case pair; this
    // asserts the rules the table really states, on every run.
    for (int i = 0; i < n; ++i) {
        if (biome[i] < 0) continue;
        for (int k = graph.offset[i]; k < graph.offset[i + 1]; ++k) {
            const int j = graph.list[k];
            if (j <= i || biome[j] < 0) continue;
            if ((table[biome[i]].adjacency_mask >> biome[j]) & 1u) {
                if (out.adj_violations == 0) { out.adj_a = biome[i]; out.adj_b = biome[j]; }
                ++out.adj_violations;
            }
        }
    }

    // --- edge taper ---
    // No land above sea level past r = 0.95, and terrain under the void
    // threshold on the r = 1 ring.
    out.max_h_outer = w.max_h_outer;
    {
        const float R = wp.radius;
        // The worst case on the rim ring is its highest point.
        float worst = -1.0e9f;
        for (int k = 0; k < 720; ++k) {
            const float a = static_cast<float>(k) * (6.28318530718f / 720.0f);
            const float x = R * std::cos(a), z = R * std::sin(a);
            const float h = layer0_height(x, z, 1.0f, w.l0);
            if (h > worst) worst = h;
        }
        out.rim_height = worst;
        // The requirement is that land has fallen away to ocean before the
        // rim -- not that it is already in the void. The void begins past
        // r = 1 and is the caller's business, not the field's.
        out.taper_ok = (out.max_h_outer <= wp.sea_level) && (out.rim_height <= wp.sea_level);
    }

    // --- spawn ---
    // Deterministic by construction: the calmest coastal land cell, ties
    // broken on distance from the origin and then on index. The harness
    // asserts the properties the design doc wants of it.
    {
        size_t calmest = 0;
        for (size_t b = 1; b < nb; ++b) {
            if (table[b].danger_preferred < table[calmest].danger_preferred) calmest = b;
        }
        int best = -1;
        for (int i = 0; i < n; ++i) {
            if (biome[i] != static_cast<int>(calmest) || !cells[i].mostly_land()) continue;
            bool coastal = false;
            for (int k = graph.offset[i]; k < graph.offset[i + 1]; ++k) {
                if (!cells[graph.list[k]].mostly_land()) { coastal = true; break; }
            }
            if (!coastal) continue;
            if (best < 0) { best = i; continue; }
            if (cells[i].danger < cells[best].danger) best = i;
            else if (cells[i].danger == cells[best].danger &&
                     cells[i].norm_area < cells[best].norm_area) best = i;
        }
        out.spawn_cell = best;
        out.spawn_coastal = (best >= 0);
        out.spawn_calmest = (best >= 0);
    }

    // --- landmasses and connectivity ---
    // Every connected component of land cells, not just the spawn one. The
    // count and the spawn landmass's share are how islandness is measured:
    // one component holding ~100% is a Pangaea, several is an archipelago.
    // Neither is a failure. By boat is the real requirement -- land plus
    // ocean must reach every biome, or some of them are on islands nobody
    // can get to.
    {
        std::vector<int> comp(n, -1);
        std::vector<int> stack;
        int land_total = 0;
        for (int i = 0; i < n; ++i) if (cells[i].mostly_land()) ++land_total;
        for (int i = 0; i < n; ++i) {
            if (!cells[i].mostly_land() || comp[i] >= 0) continue;
            const int id = out.landmasses++;
            int size = 0;
            comp[i] = id;
            stack.push_back(i);
            while (!stack.empty()) {
                const int c = stack.back(); stack.pop_back();
                ++size;
                for (int k = graph.offset[c]; k < graph.offset[c + 1]; ++k) {
                    const int nb2 = graph.list[k];
                    if (comp[nb2] >= 0 || !cells[nb2].mostly_land()) continue;
                    comp[nb2] = id;
                    stack.push_back(nb2);
                }
            }
            if (out.spawn_cell >= 0 && comp[out.spawn_cell] == id) out.home_cells = size;
        }
        out.home_share = land_total > 0
                       ? static_cast<float>(out.home_cells) / land_total : 0.0f;
        // By ring: which fifth of the land's area each cell's centroid is in.
        std::vector<int> comp_size(out.landmasses, 0);
        for (int i = 0; i < n; ++i) if (comp[i] >= 0) ++comp_size[comp[i]];
        const float ring_r = wp.r_land * wp.land_radius;   // the danger rings' own scale
        const float inv_l2 = 1.0f / (ring_r * ring_r);
        for (int i = 0; i < n; ++i) {
            if (cells[i].total_area <= 0.0f) continue;
            const float t = (cells[i].cx * cells[i].cx + cells[i].cz * cells[i].cz) * inv_l2;
            if (t >= 1.0f) continue;
            const int k = std::min(4, static_cast<int>(t * 5.0f));
            ++out.ring_cells[k];
            if (comp[i] < 0) continue;
            ++out.ring_land[k];
            out.ring_mass[k] += land_total > 0 ? static_cast<float>(comp_size[comp[i]]) / land_total : 0.0f;
        }
    }

    // --- ADR-015 decision 3: is the ring CLOSED, and who is outside it? ---
    //
    // Closure is the acceptance test, and the profile is written so that it
    // holds by construction: the crest is lifted to max(abs_m over sea level,
    // rise_m over the ground under it), so it clears both at every point.
    // This walks the ring and verifies the implementation rather than hoping
    // for the property -- every 100 m round it, which at r 0.69 is about 430
    // samples, comparing the crest against the ground 20 m either side of the
    // ring and against sea level.
    out.r_wall = w.r_wall;
    out.wall_target = w.wall_target;
    if (w.r_wall_m > 0.0f) {
        out.wall_outside = w.wall_outside;
        if (stats.outside_area > 0.0)
            out.wall_pocket = static_cast<float>(stats.outside_other_area / stats.outside_area);
        // No outside-tier cell may sit inside the ring. The whole point.
        const float wall_na = w.r_wall * w.r_wall;
        for (int i = 0; i < n; ++i) {
            const int b = biome[i];
            if (b < 0 || cells[i].norm_area >= wall_na) continue;
            if (table[b].centre_radius > 0.0f) continue;
            if (table[b].tier > 0 && table[b].tier <= table.wall.outside_tier) ++out.wall_tier_breaks;
        }
        out.wall_worst_rise = 1.0e9f;
        out.wall_worst_abs = 1.0e9f;
        const float step_m = 100.0f;
        const int   nstep = static_cast<int>(2.0f * 3.14159265f * w.r_wall_m / step_m);
        // Points round a circle without trigonometry: march a unit vector by
        // a small rotation written as its own tangent step and renormalise
        // with sqrt, which is the trick the cave tunnels already use.
        const float dth = 2.0f * 3.14159265f / static_cast<float>(nstep > 8 ? nstep : 8);
        float ux = 1.0f, uz = 0.0f;
        for (int k = 0; k < (nstep > 8 ? nstep : 8); ++k) {
            const float nx = ux - uz * dth, nz = uz + ux * dth;
            const float inv = 1.0f / std::sqrt(nx * nx + nz * nz);
            ux = nx * inv; uz = nz * inv;
            const float cx = ux * w.r_wall_m, cz = uz * w.r_wall_m;
            const float rc = std::sqrt(cx * cx + cz * cz) / wp.radius;
            const float crest = terrain_height(w, wp, table, cx, cz, rc);
            // The ground the ring has to clear is what is there outside its
            // own footprint, both sides: a crest that merely matches the hill
            // it crosses is a ramp, not a wall.
            float worst_ground = -1.0e9f;
            for (int sdir = -1; sdir <= 1; sdir += 2) {
                const float off = static_cast<float>(sdir) * (0.5f * table.wall.width_m + 20.0f);
                const float gx = ux * (w.r_wall_m + off), gz = uz * (w.r_wall_m + off);
                const float gr = std::sqrt(gx * gx + gz * gz) / wp.radius;
                const float g = terrain_height(w, wp, table, gx, gz, gr);
                if (g > worst_ground) worst_ground = g;
            }
            const float over_ground = crest - worst_ground;
            const float over_sea = crest - table.sea_level;
            if (over_ground < out.wall_worst_rise) out.wall_worst_rise = over_ground;
            if (over_sea < out.wall_worst_abs) out.wall_worst_abs = over_sea;
            // A gap is a place a player or a raft gets through: the crest
            // level with what is beside it, or not clear of the water.
            if (over_ground <= 0.0f || over_sea <= 0.0f) ++out.wall_gaps;
        }
    }

    // --- v29: LOD agreement ON THE RING'S FACE ------------------------------
    //
    // HEIGHT IS THE WRONG MEASURE ON A NEAR-VERTICAL SURFACE, and the main
    // LOD check above is in height: it compares terrain_height at each voxel
    // against LOD 0, which on this face reports 12.6 m for a surface the eye
    // sees move 1 m. It is also sampled on a 22 x 22 grid over the whole
    // disc, about one point per 740 m, so the 300 m band lands in it rarely
    // and the 3D face -- which is in the DENSITY, not the height -- does not
    // land in it at all.
    //
    // So the face is measured in the unit it is authored in: RADIAL METRES,
    // how far the face moves perpendicular to itself. March in along the
    // radial at a fixed height, find where the density changes sign, and
    // compare that radius at each voxel against LOD 0's. The limit is the
    // voxel, as it is for the height check, and it means the same thing
    // there as here: a player walking towards the ring must not see the face
    // shift by more than the detail the level is carrying.
    if (table.wall.present && w.r_wall_m > 0.0f && w.wall_crest_m > 0.0f &&
        (table.wall.face_relief_m > 0.0f || table.wall.strata_m > 0.0f)) {
        const float hw = 0.5f * table.wall.width_m;
        const WallParams wpar = wall_params(w, table);
        // The bearings are marched as the closure check marches them: a unit
        // vector turned by its own tangent step and renormalised, because
        // invariant 9 has no trigonometry to offer and this runs beside the
        // generator.
        const int NB = 12;
        const float dth = 2.0f * 3.14159265f / static_cast<float>(NB);
        float ux = 1.0f, uz = 0.0f;
        float worst = 0.0f;
        int probes = 0;
        for (int k = 0; k < NB; ++k) {
            const float nx = ux - uz * dth, nz = uz + ux * dth;
            const float inv = 1.0f / std::sqrt(nx * nx + nz * nz);
            ux = nx * inv; uz = nz * inv;
            for (int hs = 0; hs < 2; ++hs) {
                // Two heights up the face, as a share of the crest over the
                // sea: low enough to be on the skirt and high enough to be
                // under the rim on any seed.
                const float y = table.sea_level + (hs == 0 ? 0.45f : 0.75f) *
                                                  (w.wall_crest_m - table.sea_level);
                // The face's radius at this height and voxel, or -1 where the
                // radial never crosses the surface in the ring's own band.
                float at[9];
                int   have = 0;
                float voxel = 0.5f;
                for (int L = 0; L < 8; ++L, voxel *= 2.0f) {
                    const float rw0 = wall_ring_radius(ux * w.r_wall_m, uz * w.r_wall_m,
                                                       w.r_wall_m, wpar);
                    float prev = -1.0f, found = -1.0f;
                    for (float rr = rw0 + hw; rr >= rw0; rr -= 0.5f) {
                        const float d = terrain_density(w, wp, table, ux * rr, y, uz * rr, voxel);
                        if (d > 0.0f) {          // into rock: the face is between here and the last step
                            if (prev > 0.0f) {
                                float lo = rr, hi = prev;   // lo in rock, hi in air
                                for (int b = 0; b < 14; ++b) {
                                    const float mid = 0.5f * (lo + hi);
                                    if (terrain_density(w, wp, table, ux * mid, y, uz * mid, voxel) > 0.0f) lo = mid;
                                    else hi = mid;
                                }
                                found = 0.5f * (lo + hi);
                            }
                            break;
                        }
                        prev = rr;
                    }
                    at[L] = found;
                    if (found > 0.0f) ++have;
                }
                if (at[0] < 0.0f || have < 8) continue;   // no face here at every level: nothing to compare
                ++probes;
                voxel = 0.5f;
                for (int L = 0; L < 8; ++L, voxel *= 2.0f) {
                    const float dr = std::fabs(at[L] - at[0]) / voxel;
                    if (dr > worst) worst = dr;
                }
            }
        }
        out.face_lod = worst;
        out.face_probes = probes;
    }

    // --- v30: the talus apron ------------------------------------------------
    //
    // MEASURED ON THE HEIGHTFIELD, which is the whole reason the apron is one:
    // terrain_height minus terrain_height_nowall is exactly the ring's
    // contribution, and outside the foot wall_lift adds nothing, so the
    // difference IS the apron. No A/B run and no second world.
    //
    // Three things are asserted and the fourth is reported. The GRADIENT is
    // the one that matters -- the apron exists to be the ramp to the cliff
    // foot, so the ground on it must stay inside the character's climb, and
    // this measures the real ground, the terrain's own slope included, not
    // just the apron's analytic profile. It must not CLIMB outward either: a
    // pile that rises away from the cliff is a trench against it, which is a
    // pit the player falls into rather than a ramp.
    if (w.r_wall_m > 0.0f && table.wall.present && table.wall.talus_rise_m > 0.0f) {
        const WallParams wpar = wall_params(w, table);
        const float hw   = 0.5f * table.wall.width_m;
        const float span = table.wall.talus_run_m * (1.0f + table.wall.talus_vary) + 4.0f;
        const int NB = 16;
        const float dth = 2.0f * 3.14159265f / static_cast<float>(NB);
        float ux = 1.0f, uz = 0.0f;
        float rise = 0.0f, grade = 0.0f, lodw = 0.0f, bump = 0.0f;
        int probes = 0;
        for (int k = 0; k < NB; ++k) {
            const float nx = ux - uz * dth, nz = uz + ux * dth;
            const float inv = 1.0f / std::sqrt(nx * nx + nz * nz);
            ux = nx * inv; uz = nz * inv;
            const float rw0 = wall_ring_radius(ux * w.r_wall_m, uz * w.r_wall_m, w.r_wall_m, wpar);
            float prev_h = 0.0f, prev_a = 0.0f;
            bool have_prev = false;
            for (float t = 0.0f; t <= span; t += 0.5f) {
                const float rr = rw0 + hw + t;
                const float px = ux * rr, pz = uz * rr;
                const float rn = rr / wp.radius;
                const float h  = terrain_height(w, wp, table, px, pz, rn, 0.0f);
                const float h0 = terrain_height_nowall(w, wp, table, px, pz, rn, 0.0f);
                const float ap = h - h0;
                if (ap > rise) rise = ap;
                if (have_prev) {
                    // THE APRON'S OWN GRADIENT, not the ground's. Ground
                    // outside the ring can be a cliff of its own and that is
                    // not the apron's doing; what the apron must not do is
                    // ADD a gradient the character cannot climb. (The first
                    // version measured the finished height and read 7.15 --
                    // a real hillside 30 m from the foot.)
                    const float g = std::fabs(ap - prev_a) / 0.5f;
                    if (g > grade) grade = g;
                    const float up = ap - prev_a;      // the apron climbing OUTWARD
                    if (up > bump) bump = up;
                }
                prev_h = h; prev_a = ap; have_prev = true;
                // LOD: the apron's own height at this column, per voxel.
                if (ap > 1.0f) {
                    ++probes;
                    float voxel = 0.5f;
                    for (int L = 1; L < 8; ++L) {
                        voxel *= 2.0f;
                        const float hv  = terrain_height(w, wp, table, px, pz, rn, voxel);
                        const float hv0 = terrain_height_nowall(w, wp, table, px, pz, rn, voxel);
                        const float dv = std::fabs((hv - hv0) - ap) / voxel;
                        if (dv > lodw) lodw = dv;
                    }
                }
            }
        }
        out.talus_rise = rise;
        out.talus_grade = grade;
        out.talus_lod = lodw;
        out.talus_bump = bump;
        out.talus_probes = probes;
    }

    // --- layer 0 prototype readings ---
    {
        out.raw_land = w.knee_raw_land;
        out.knee_land = w.knee_land;
        out.knee_ms = w.knee_ms;
        out.regime_size = w.l0.regime_freq > 0.0f ? 1.0f / w.l0.regime_freq : 0.0f;
        out.regime_mean = w.l0.regime_mean;
        out.regime_amp = w.l0.regime_amp;
        const SpawnPoint sp = find_spawn(w, wp, table);
        out.spawn_strict = sp.strict;
        out.spawn_relaxed_out = sp.relaxed_out;
        out.spawn_relax = sp.relax_used;
        out.spawn_dist = std::sqrt(sp.x * sp.x + sp.z * sp.z);
        {
            int most = 0;
            for (int c = 0; c < sp.criteria && c < 8; ++c)
                if (sp.failed[c] > most) { most = sp.failed[c]; out.spawn_fail_worst = c; }
        }
        const FootReach fr = foot_reach(w, wp, sp.x, sp.z, 384);
        out.reach_share = fr.reach_share;
        out.reach_biomes = fr.biomes_reached;
        out.biomes_present = fr.biomes_present;
        out.shelf_km2 = fr.shelf_km2;
    }

    if (out.spawn_cell >= 0) {
        std::vector<char> seen(n, 0);
        std::vector<int> stack;
        stack.push_back(out.spawn_cell);
        seen[out.spawn_cell] = 1;
        std::vector<char> biome_seen(nb, 0);
        while (!stack.empty()) {
            const int c = stack.back(); stack.pop_back();
            if (biome[c] >= 0) biome_seen[biome[c]] = 1;
            for (int k = graph.offset[c]; k < graph.offset[c + 1]; ++k) {
                const int nb2 = graph.list[k];
                if (seen[nb2]) continue;
                seen[nb2] = 1;
                stack.push_back(nb2);
            }
        }
        out.boat_all_biomes = true;
        for (size_t b = 0; b < nb; ++b) {
            if (count[b] > 0 && !biome_seen[b]) out.boat_all_biomes = false;
        }
    }

    // --- layer 7: entrances ---
    {
        out.entrance_trunks = w.entrance_count;
        out.entrance_segs = static_cast<int>(w.entrances.size());
        double reach = 0.0;
        for (size_t m = 0; m < w.entrance_mouths.size(); ++m) {
            const SeedWorld::EntranceMouth& em = w.entrance_mouths[m];
            reach += em.reach;
            // One metre under the lip, not a column scan: a shaft is tilted up
            // to 0.85 lateral metres per metre of drop, so it leaves a plumb
            // line within a few metres and the rock beside it is not a seal.
            if (terrain_density(w, wp, table, em.x, em.y - 1.0f, em.z) > 0.0f) {
                ++out.entrance_mouth_sealed;
            }
        }
        if (!w.entrance_mouths.empty()) {
            out.entrance_reach = static_cast<float>(reach / w.entrance_mouths.size());
        }
        // Placed caves: every capsule's axis must be air wherever it is
        // underground, every metre of it. The capsules chain end to start
        // from the mouth to the last chamber, so an open axis is a walk from
        // daylight to the chamber: reachability, not just presence.
        out.cave_cells = w.cave_cells;
        out.cave_filled = w.cave_filled;
        out.cave_count.assign(table.size(), 0);
        for (size_t m = 0; m < w.caves.size(); ++m) ++out.cave_count[size_t(w.caves[m].biome)];
        out.caves_built = static_cast<int>(w.caves.size());
        for (size_t m = 0; m < w.entrances.size() && !w.caves.empty(); ++m) {
            const SeedWorld::EntranceSeg& e = w.entrances[m];
            const float dx = e.bx - e.ax, dy = e.by - e.ay, dz = e.bz - e.az;
            const int steps = 1 + static_cast<int>(std::sqrt(dx * dx + dy * dy + dz * dz));
            for (int k = 0; k <= steps; ++k) {
                const float t = static_cast<float>(k) / static_cast<float>(steps);
                const float px = e.ax + dx * t, py = e.ay + dy * t, pz = e.az + dz * t;
                const float rr = std::sqrt(px * px + pz * pz) / wp.radius;
                if (py > terrain_height(w, wp, table, px, pz, rr)) continue;
                if (terrain_density(w, wp, table, px, py, pz) > 0.0f) { ++out.entrance_pinched; break; }
            }
        }
        // Placed caves: no breach. Past the mouth and its throat (the first
        // two capsules), every metre of every capsule has at least a metre
        // of ground over its carve (radius, feathering, wall noise) -- a
        // tunnel that runs out under a slope or the seabed is a second,
        // unplanned mouth, and under the sea a hole onto lit water.
        for (size_t m = 0; m < w.caves.size(); ++m) {
            const SeedWorld::Cave& c = w.caves[m];
            bool breached = false;
            for (int k = c.sealed ? 0 : 2; k < c.seg_count && !breached; ++k) {
                // The tunnel's first capsules inside twice the mouth's radius
                // are the mouth's own reach, as build_caves exempts them.
                if (!c.sealed && static_cast<float>(k - 1) * table.caves.segment <=
                                     2.0f * w.entrances[static_cast<size_t>(c.seg_begin)].ra) continue;
                const SeedWorld::EntranceSeg& e = w.entrances[static_cast<size_t>(c.seg_begin + k)];
                const float dx = e.bx - e.ax, dy = e.by - e.ay, dz = e.bz - e.az;
                const int steps = 1 + static_cast<int>(std::sqrt(dx * dx + dy * dy + dz * dz));
                // From a quarter along, as build_caves checks it: each capsule's
                // start is the one before's end, and the first tunnel
                // capsule's start is the throat, the mouth's own lip.
                for (int q = (steps + 3) / 4; q <= steps && !breached; ++q) {
                    const float t = static_cast<float>(q) / static_cast<float>(steps);
                    const float px = e.ax + dx * t, py = e.ay + dy * t, pz = e.az + dz * t;
                    const float r = e.ra + (e.rb - e.ra) * t + wp.entrance_falloff + w.cave_wall_amp;
                    const float rr = std::sqrt(px * px + pz * pz) / wp.radius;
                    // Under the REAL surface: layer 6's overhang term can drop
                    // it up to strength x overhang_scale under the 2.5D height.
                    int bio[8];
                    float bw[8];
                    const int nb = biome_mix(w, wp, px, pz, bio, bw);
                    float ov = 0.0f;
                    for (int b2 = 0; b2 < nb; ++b2) ov += bw[b2] * table[bio[b2]].overhang_strength;
                    const float cover = terrain_height(w, wp, table, px, pz, rr) - ov * wp.overhang_scale - (py + r);
                    if (cover < 1.0f) {
                        breached = true;
                        out.breach_x = px; out.breach_y = py; out.breach_z = pz; out.breach_cover = cover;
                    }
                }
            }
            if (breached) ++out.caves_breached;
        }
        // Shafts: every 16th segment, sampled at its midpoint. Exhaustive
        // costs a minute over 200 seeds; --entrances does it exhaustively.
        for (size_t m = 0; m < w.entrances.size() && w.caves.empty(); m += 16) {
            const SeedWorld::EntranceSeg& e = w.entrances[m];
            const float mx = 0.5f * (e.ax + e.bx);
            const float my = 0.5f * (e.ay + e.by);
            const float mz = 0.5f * (e.az + e.bz);
            const float rr = std::sqrt(mx * mx + mz * mz) / wp.radius;
            if (my > terrain_height(w, wp, table, mx, mz, rr)) continue;
            if (terrain_density(w, wp, table, mx, my, mz) > 0.0f) ++out.entrance_pinched;
        }
    }

    out.river_segments     = static_cast<int>(w.rivers.size());
    out.river_paths_total  = w.river_paths_total;
    out.river_paths_to_ocean = w.river_paths_to_ocean;
    out.river_ascending    = w.river_ascending;

    // --- slope budget ---
    // Measured over a 4 m baseline, not the sampling step: walkability is a
    // local property, and a 100 m baseline would average every cliff away.
    {
        const int   SG = 192;
        const float R = wp.radius, ss = 2.0f * R / SG, e = 4.0f;
        int land_n = 0, gentle = 0;
        for (int gj = 0; gj < SG; ++gj) {
            const float z = -R + (gj + 0.5f) * ss;
            for (int gi = 0; gi < SG; ++gi) {
                const float x = -R + (gi + 0.5f) * ss;
                const float rr = std::sqrt(x * x + z * z) / R;
                if (rr > 1.0f) continue;
                if (layer0_height(x, z, rr, w.l0) <= wp.sea_level) continue;
                ++land_n;
                const float h0 = terrain_height(w, wp, table, x, z, rr);
                const float hx = terrain_height(w, wp, table, x + e, z,
                                                std::sqrt((x + e) * (x + e) + z * z) / R);
                const float hz = terrain_height(w, wp, table, x, z + e,
                                                std::sqrt(x * x + (z + e) * (z + e)) / R);
                const float gx = (hx - h0) / e, gz = (hz - h0) / e;
                const float deg = std::atan(std::sqrt(gx * gx + gz * gz)) * (180.0f / 3.14159265f);
                if (deg < 30.0f) ++gentle;
            }
        }
        out.slope_gentle = land_n > 0 ? static_cast<float>(gentle) / land_n : 1.0f;
    }

    // --- ADR-021 decision 4 (revised): the mountains ---
    // Every candidate placed and as tall as it was asked to be (MEASURED,
    // as the finished ground has it: apex over the lowest ground just
    // outside the footprint), how many stand near the start, LOD agreement
    // over the massifs themselves (the main check's 22 x 22 probes rarely
    // land on one), and how steep the mountain row is.
    if (w.mountains.count > 0) {
        const MountainParams& mp = w.mountains;
        const float R = wp.radius;
        out.mt_on = true;
        out.mt_parents = w.mountain_parents;
        out.mt_count = mp.count;
        out.mt_candidates = w.boss_candidates;
        out.mt_true = w.true_summit;
        std::vector<MountainPeak> pk;
        mountain_peaks(w, wp, table, pk);
        out.mt_cand_prom_min = 1.0e9f;
        for (size_t i = 0; i < pk.size(); ++i) {
            const float prom = pk[i].y - pk[i].base;
            if (static_cast<int>(i) < w.boss_candidates) out.mt_cand_prom_min = std::min(out.mt_cand_prom_min, prom);
            if (static_cast<int>(i) < w.mountain_parents) {
                out.mt_prom_max = std::max(out.mt_prom_max, prom);
                out.mt_prom_min = std::min(out.mt_prom_min, prom);
            }
        }
        if (w.boss_candidates == 0) out.mt_cand_prom_min = 0.0f;
        if (w.true_summit >= 0) {
            const float ang = std::atan2(mp.cz[w.true_summit], mp.cx[w.true_summit]);
            out.mt_true_quad = static_cast<int>(std::floor((ang + 3.14159265f) / (0.5f * 3.14159265f))) & 3;
        }
        const SpawnPoint spn = find_spawn(w, wp, table);
        for (int i = 0; i < w.mountain_parents; ++i) {
            const float dx = mp.cx[i] - spn.x, dz = mp.cz[i] - spn.z;
            if (dx * dx + dz * dz < 5000.0f * 5000.0f) ++out.mt_near_spawn;
        }
        // LOD over each massif: its centre and eight points half way out and
        // eight at four fifths, at every LOD from 0.5 m to 64 m.
        static const float c8[8] = {1.0f, 0.7071f, 0.0f, -0.7071f, -1.0f, -0.7071f, 0.0f, 0.7071f};
        static const float s8[8] = {0.0f, 0.7071f, 1.0f, 0.7071f, 0.0f, -0.7071f, -1.0f, -0.7071f};
        for (int i = 0; i < mp.count; ++i) {
            for (int q = 0; q < 17; ++q) {
                const float f = q == 0 ? 0.0f : (q <= 8 ? 0.5f : 0.8f);
                const float x = mp.cx[i] + c8[q % 8] * f * mp.rb[i];
                const float z = mp.cz[i] + s8[q % 8] * f * mp.rb[i];
                const float rr = std::sqrt(x * x + z * z) / R;
                const float h0 = terrain_height(w, wp, table, x, z, rr, 0.0f);
                float voxel = 0.5f;
                for (int L = 0; L < 8; ++L) {
                    const float hl = terrain_height(w, wp, table, x, z, rr, voxel);
                    out.mt_lod = std::max(out.mt_lod, std::fabs(hl - h0) / voxel);
                    voxel *= 2.0f;
                }
            }
        }
        // The mountain row's own steepness, on a 60 m grid over its cells.
        if (table.mountains.row >= 0) {
            double row_land = 0.0, all_land = 0.0;
            for (int i = 0; i < n; ++i) {
                if (biome[i] < 0) continue;
                all_land += cells[i].land_area;
                if (biome[i] == table.mountains.row) row_land += cells[i].land_area;
            }
            out.mt_share = all_land > 0.0 ? static_cast<float>(row_land / all_land) : 0.0f;
            int steep = 0, tot = 0;
            const float e = 4.0f;
            for (int i = 0; i < mp.count; ++i) {
                const float span = mp.rb[i];
                for (int a = -6; a <= 6; ++a) {
                    for (int b = -6; b <= 6; ++b) {
                        const float x = mp.cx[i] + span * a / 6.0f, z = mp.cz[i] + span * b / 6.0f;
                        if (mountain_lift(x, z, mp, 0.0f) < table.mountains.snowline_m) continue;
                        const float h0 = terrain_height(w, wp, table, x, z, std::sqrt(x * x + z * z) / R);
                        const float hx = terrain_height(w, wp, table, x + e, z, std::sqrt((x + e) * (x + e) + z * z) / R);
                        const float hz = terrain_height(w, wp, table, x, z + e, std::sqrt(x * x + (z + e) * (z + e)) / R);
                        const float gx = (hx - h0) / e, gz = (hz - h0) / e;
                        ++tot;
                        if (gx * gx + gz * gz > 1.4202f) ++steep;   // tan(50 deg)^2
                    }
                }
            }
            out.mt_cliff = tot > 0 ? static_cast<float>(steep) / tot : 0.0f;
        }
    }

    // --- LOD agreement ---
    // The design doc calls this a correctness property, not a performance
    // tweak: if a chunk meshed at 2 m disagrees with the same ground meshed at
    // 0.5 m, terrain visibly changes shape as the player walks towards it.
    // Reported as a multiple of the LOD's own voxel size, so 1.0 is the limit.
    {
        const float R = wp.radius;
        const int   LG = 22;
        // Over the LAND's disc (v38): the same 22 x 22 probes the check has
        // always taken, rather than a sparser grid that spends a third of
        // itself on open sea when the disc grows past the land.
        const float L = wp.land_radius;
        const float ls = 2.0f * L / LG;
        float worst = 0.0f;
        for (int gj = 0; gj < LG; ++gj) {
            const float z = -L + (gj + 0.5f) * ls;
            for (int gi = 0; gi < LG; ++gi) {
                const float x = -L + (gi + 0.5f) * ls;
                const float rr = std::sqrt(x * x + z * z) / R;
                if (rr > 1.0f) continue;
                const float h0 = terrain_height(w, wp, table, x, z, rr, 0.0f);
                float voxel = 0.5f;
                for (int L = 0; L < 8; ++L) {          // 0.5 m through 64 m
                    const float hl = terrain_height(w, wp, table, x, z, rr, voxel);
                    const float ratio = std::fabs(hl - h0) / voxel;
                    if (ratio > worst) { worst = ratio; out.lod_x = x; out.lod_z = z; out.lod_voxel = voxel; }
                    voxel = voxel * 2.0f;
                }
            }
        }
        out.lod_worst = worst;
    }

    // --- blend seams ---
    // The field blends biome properties over the 4 nearest cells. Up to v8
    // a fifth could still carry weight, and where the 4th and 5th traded
    // places that weight was cut: straight-line steps in the heightfield up
    // to 63 m, and overhang walls along the same lines. The golden hash
    // samples one point per 156 m and never saw a feature a few metres wide,
    // which is how it lasted eight generator versions.
    //
    // So this walks straight lines across the disc, finds every place the
    // nearest-4 set changes, and measures the STEP there: the change across
    // 2 mm less a tenth of the change across 2 cm. A slope scales with the
    // distance and cancels; a step does not. Metres, worst over the seed.
    {
        const float R = wp.radius;
        auto key_at = [&](float x, float z) {
            const float wx = x + wp.warp_amp * fbm(x * wp.warp_freq, z * wp.warp_freq, 2, 2.0f, 0.5f, w.s_wx);
            const float wz = z + wp.warp_amp * fbm(x * wp.warp_freq, z * wp.warp_freq, 2, 2.0f, 0.5f, w.s_wz);
            int id[4] = {-1, -1, -1, -1};
            float dd[4];
            w.lookup.nearest4(w.pts, wx, wz, id, dd);
            std::sort(id, id + 4);
            return (static_cast<uint64_t>(id[0] & 0xFFFF)) | (static_cast<uint64_t>(id[1] & 0xFFFF) << 16) |
                   (static_cast<uint64_t>(id[2] & 0xFFFF) << 32) | (static_cast<uint64_t>(id[3] & 0xFFFF) << 48);
        };
        // Layer 4's base, BEFORE the river carve: the carve has its own
        // discontinuity where two segments of different widths meet (up to
        // 0.37 m, measured while building this check), which is layer 5's
        // and would otherwise be charged to the blend.
        auto hgt = [&](float x, float z) {
            return terrain_base(w, wp, table, x, z, std::sqrt(x * x + z * z) / R);
        };
        // The 3D term at a FIXED height, so anything that moves the
        // heightfield cancels and what is left is the overhang/cave blend.
        auto term = [&](float x, float y, float z) {
            const float h = terrain_height(w, wp, table, x, z, std::sqrt(x * x + z * z) / R);
            return terrain_density(w, wp, table, x, y, z) - (h - y);
        };
        // Two headings, neither axis-aligned, eight lines each.
        const float dirs[2][2] = {{0.8f, 0.6f}, {-0.6f, 0.8f}};
        float worst_h = 0.0f, worst_t = 0.0f;
        int crossings = 0;
        for (int dh = 0; dh < 2; ++dh) {
            const float dx = dirs[dh][0], dz = dirs[dh][1];
            const float px = -dz, pz = dx;      // perpendicular, for the offsets
            for (int li = 0; li < 8; ++li) {
                const float off = (static_cast<float>(li) / 7.0f * 2.0f - 1.0f) * 0.7f * R;
                const float half = std::sqrt(0.81f * R * R - off * off);
                const float ox = px * off, oz = pz * off;
                const float step = 4.0f;
                uint64_t prev = key_at(ox - dx * half, oz - dz * half);
                for (float s = -half + step; s <= half; s += step) {
                    const uint64_t cur = key_at(ox + dx * s, oz + dz * s);
                    if (cur == prev) continue;
                    float a = s - step, b = s;
                    for (int it = 0; it < 28; ++it) {
                        const float m = 0.5f * (a + b);
                        if (key_at(ox + dx * m, oz + dz * m) == prev) a = m; else b = m;
                    }
                    const float c = 0.5f * (a + b);
                    const float cx = ox + dx * c, cz = oz + dz * c;
                    const float r1 = 0.001f, r2 = 0.01f;
                    const float h1 = hgt(cx + dx * r1, cz + dz * r1) - hgt(cx - dx * r1, cz - dz * r1);
                    const float h2 = hgt(cx + dx * r2, cz + dz * r2) - hgt(cx - dx * r2, cz - dz * r2);
                    const float y0 = hgt(cx, cz);
                    // The 3D step at THREE heights, and the median of them.
                    // Layer 6's simplex noise has small jumps of its own at
                    // its simplex boundaries (the classic kernel's radius^2
                    // 0.6 reaches past the simplex; gaps.md), and v38 put a
                    // crossing within a centimetre of one: 0.055 m, 34 m under
                    // the sea, with the blended strength identical on both
                    // sides. A blend step scales the noise at every height; a
                    // boundary is a plane, and passes within 1 cm of the
                    // crossing at one height, not three.
                    float stv[3];
                    const float ys[3] = {y0, y0 + 3.1f, y0 - 2.3f};
                    for (int q = 0; q < 3; ++q) {
                        const float t1 = term(cx + dx * r1, ys[q], cz + dz * r1) - term(cx - dx * r1, ys[q], cz - dz * r1);
                        const float t2 = term(cx + dx * r2, ys[q], cz + dz * r2) - term(cx - dx * r2, ys[q], cz - dz * r2);
                        stv[q] = std::fabs(t1 - t2 * 0.1f) / 0.9f;
                    }
                    std::sort(stv, stv + 3);
                    const float sh = std::fabs(h1 - h2 * 0.1f) / 0.9f;
                    const float st = stv[1];
                    worst_h = std::max(worst_h, sh);
                    if (st > worst_t) { out.seam_tx = cx; out.seam_tz = cz; out.seam_ty = y0; }
                    worst_t = std::max(worst_t, st);
                    ++crossings;
                    prev = cur;
                }
            }
        }
        out.seam_h = worst_h;
        out.seam_t = worst_t;
        out.seam_crossings = crossings;
    }

    // --- land coverage ---
    // Every point of dry land must have a LAND cell among the four the
    // blend reads, or it has no biome: layer 4 gets no profile (the shape is
    // bare layer 0), the material takes the seabed, nothing grows on it. Up
    // to v21 a cell was land only when more than half of it was, and on the
    // archipelago a coast's mostly-sea cells left whole beaches of it --
    // 365 m from the spawn on seed 0. Sampled on the final height, so it is
    // the ground a player stands on.
    {
        const float R = wp.radius;
        const int   CG = 192;
        const float cs = 2.0f * R / CG;
        int dry = 0, bare = 0;
        for (int gj = 0; gj < CG; ++gj) {
            const float z = -R + (gj + 0.5f) * cs;
            for (int gi = 0; gi < CG; ++gi) {
                const float x = -R + (gi + 0.5f) * cs;
                const float rr = std::sqrt(x * x + z * z) / R;
                if (rr > 1.0f) continue;
                if (layer0_height(x, z, rr, w.l0) < wp.sea_level - 0.05f) continue;
                if (terrain_height(w, wp, table, x, z, rr) <= wp.sea_level + 0.25f) continue;
                // ADR-015: not the ring. This check exists for land the world
                // GREW with no biome cell in reach -- bare layer 0 with no
                // profile, the seabed's material, nothing growing on it. The
                // ring is built stone standing over the sea on purpose, it
                // has no biome by design, and every placement layer already
                // keeps off it. Measured: 10 samples in 534k, all of them
                // here (0 with --no-wall).
                if (wall_near(w, table, x, z, 0.0f)) continue;
                ++dry;
                int b[4]; float wt[4];
                const int nm = biome_mix(w, wp, x, z, b, wt);
                float sum = 0.0f;
                for (int k = 0; k < nm; ++k) sum += wt[k];
                if (sum <= 0.0f) ++bare;
            }
        }
        out.cover_dry = dry;
        out.cover_bare = bare;
    }

    // --- layer 6 volumetrics ---
    // A column with more than one sign change above the ground is an actual
    // overhang. Without this, overhang_strength could be doing nothing but
    // roughening the surface and nothing would say so.
    {
        const float R = wp.radius;
        const int   CG = 13;
        const float cs = 2.0f * R / CG;
        int cols = 0, overhung = 0, sub = 0, air = 0;
        for (int gj = 0; gj < CG; ++gj) {
            const float z = -R + (gj + 0.5f) * cs;
            for (int gi = 0; gi < CG; ++gi) {
                const float x = -R + (gi + 0.5f) * cs;
                const float rr = std::sqrt(x * x + z * z) / R;
                if (rr > 1.0f) continue;
                const float surf = terrain_height(w, wp, table, x, z, rr);
                if (surf <= wp.sea_level) continue;
                ++cols;

                // Above the surface: count crossings to find overhangs.
                int crossings = 0;
                bool prev_solid = terrain_density(w, wp, table, x, surf + 60.0f, z) > 0.0f;
                for (int k = 1; k <= 40; ++k) {
                    const float y = surf + 60.0f - 100.0f * k / 40.0f;
                    const bool solid = terrain_density(w, wp, table, x, y, z) > 0.0f;
                    if (solid != prev_solid) ++crossings;
                    prev_solid = solid;
                }
                if (crossings > 1) ++overhung;

                // Below the surface: how much of it is cave.
                for (int k = 1; k <= 60; ++k) {
                    const float y = surf - 320.0f * k / 60.0f;
                    ++sub;
                    if (terrain_density(w, wp, table, x, y, z) <= 0.0f) ++air;
                }
            }
        }
        out.overhang_cols = cols > 0 ? static_cast<float>(overhung) / cols : 0.0f;
        out.cave_fraction = sub > 0 ? static_cast<float>(air) / sub : 0.0f;
    }

    // --- layer 8: trees, sampled per biome ---
    // Each candidate cell is credited to the DOMINANT biome at its own
    // position. Not to the biome of the site it was sampled around: the
    // biome lookup is domain-warped by up to 1.3 km, so a cell's site in
    // world space is usually in some other biome, and crediting by site put
    // 14 trees a hectare in rift, which plants none.
    {
        out.tree_count.assign(nb, 0.0);
        out.tree_area.assign(nb, 0.0);
        const float cell = table.trees.cell;
        for (int i = 0; i < n; ++i) {
            if (biome[i] < 0 || !cells[i].mostly_land()) continue;
            const int ci = static_cast<int>(std::floor(w.pts[i].first / cell));
            const int cj = static_cast<int>(std::floor(w.pts[i].second / cell));
            for (int jj = cj - 4; jj < cj + 4; ++jj) {
                for (int ii = ci - 4; ii < ci + 4; ++ii) {
                    const float cx = (ii + 0.5f) * cell, cz = (jj + 0.5f) * cell;
                    int bb[4];
                    float bw[4];
                    const int m = biome_mix(w, wp, cx, cz, bb, bw);
                    if (m == 0) continue;
                    // Dry ground only (v22): a coastal cell's biome now reaches the sea
                    // round it, which grows nothing and would dilute the density.
                    if (layer0_height(cx, cz, std::sqrt(cx * cx + cz * cz) / wp.radius, w.l0) <= wp.sea_level) continue;
                    int dom = 0;
                    for (int k = 1; k < m; ++k) if (bw[k] > bw[dom]) dom = k;
                    TreeInstance t;
                    if (tree_at_cell(w, wp, table, ii, jj, t)) out.tree_count[bb[dom]] += 1.0;
                    out.tree_area[bb[dom]] += cell * cell;
                }
            }
        }
    }

    // --- layer 9: rocks, sampled per biome, as the trees are ---
    {
        const size_t nk = table.rocks.present ? table.rocks.kinds.size() : 0;
        out.rock_count.assign(nk, std::vector<double>());
        out.rock_area.assign(nk, std::vector<double>());
        for (size_t kind = 0; kind < nk; ++kind) {
            out.rock_count[kind].assign(nb, 0.0);
            out.rock_area[kind].assign(nb, 0.0);
            const float cell = table.rocks.kinds[kind].cell;
            // A fixed ~64 m window whatever the cell, so a kind on a 240 m
            // grid is sampled over the same ground a boulder is rather than
            // over a fixed COUNT of its own much larger cells. 8 m gives 4
            // and 48 m and up give 1, which is what the two classes had.
            const int half = cell >= 32.0f ? 1 : static_cast<int>(std::ceil(32.0f / cell));
            for (int i = 0; i < n; ++i) {
                if (biome[i] < 0 || !cells[i].mostly_land()) continue;
                const int ci = static_cast<int>(std::floor(w.pts[i].first / cell));
                const int cj = static_cast<int>(std::floor(w.pts[i].second / cell));
                for (int jj = cj - half; jj < cj + half; ++jj) {
                    for (int ii = ci - half; ii < ci + half; ++ii) {
                        const float cx = (ii + 0.5f) * cell, cz = (jj + 0.5f) * cell;
                        int bb[4];
                        float bw[4];
                        const int m = biome_mix(w, wp, cx, cz, bb, bw);
                        if (m == 0) continue;
                        // Dry ground only (v22): a coastal cell's biome now reaches the sea
                        // round it, which grows nothing and would dilute the density.
                        if (layer0_height(cx, cz, std::sqrt(cx * cx + cz * cz) / wp.radius, w.l0) <= wp.sea_level) continue;
                        int dom = 0;
                        for (int k = 1; k < m; ++k) if (bw[k] > bw[dom]) dom = k;
                        RockInstance rk;
                        if (rock_at_cell(w, wp, table, static_cast<int>(kind), ii, jj, rk)) out.rock_count[kind][bb[dom]] += 1.0;
                        out.rock_area[kind][bb[dom]] += cell * cell;
                    }
                }
            }
            // A kind bound to an ANCHORED site (the oracle tablet's stones,
            // the satyr shrine's) stands at a handful of places a world, and
            // the cell windows above catch it only when some cell's point
            // happens to fall beside the anchor: the same 200 seeds read
            // tablet_stone at 0.018/ha, 0.004 and "nowhere" as v38's world
            // moved round them, with every tablet placed. So its own sites'
            // footprints are sampled too. These kinds are only asserted to
            // GROW (no density rule reads them), so the extra area biases
            // nothing that is judged.
            // v40: every SITE-BOUND kind, not only the anchored ones. The
            // ruins' blocks were read "configured in highland and never
            // grown" on one world and grown there on the next with nothing
            // changed but where the cell windows fell; a site-bound kind's
            // density per biome is the sites', so sampling their footprints
            // makes it a reading of the sites rather than of the windows.
            const RockKind& rkd = table.rocks.kinds[kind];
            if (rkd.site >= 0 && size_t(rkd.site) < table.sites.kinds.size()) {
                const float reach = table.sites.kinds[size_t(rkd.site)].radius_m + cell;
                const int sh = static_cast<int>(std::ceil(reach / cell));
                for (size_t si = 0; si < w.sites.size(); ++si) {
                    if (w.sites[si].kind != rkd.site) continue;
                    const int ci = static_cast<int>(std::floor(w.sites[si].x / cell));
                    const int cj = static_cast<int>(std::floor(w.sites[si].z / cell));
                    for (int jj = cj - sh; jj <= cj + sh; ++jj) {
                        for (int ii = ci - sh; ii <= ci + sh; ++ii) {
                            const float cx = (ii + 0.5f) * cell, cz = (jj + 0.5f) * cell;
                            int bb[4];
                            float bw[4];
                            const int m = biome_mix(w, wp, cx, cz, bb, bw);
                            if (m == 0) continue;
                            int dom = 0;
                            for (int k = 1; k < m; ++k) if (bw[k] > bw[dom]) dom = k;
                            RockInstance rk;
                            if (rock_at_cell(w, wp, table, static_cast<int>(kind), ii, jj, rk)) out.rock_count[kind][bb[dom]] += 1.0;
                            out.rock_area[kind][bb[dom]] += cell * cell;
                        }
                    }
                }
            }
        }
    }

    // --- layer 10: forage, sampled per biome, as the rocks are ---
    {
        out.forage_count.assign(nb, 0.0);
        out.forage_area.assign(nb, 0.0);
        std::vector<ForageInstance> fs;
        for (size_t s = 0; table.forage.present && s < table.forage.species.size(); ++s) {
            const float cell = table.forage.species[s].cell;
            for (int i = 0; i < n; ++i) {
                if (biome[i] < 0 || !cells[i].mostly_land()) continue;
                const int ci = static_cast<int>(std::floor(w.pts[i].first / cell));
                const int cj = static_cast<int>(std::floor(w.pts[i].second / cell));
                for (int jj = cj - 2; jj < cj + 2; ++jj) {
                    for (int ii = ci - 2; ii < ci + 2; ++ii) {
                        const float cx = (ii + 0.5f) * cell, cz = (jj + 0.5f) * cell;
                        int bb[4];
                        float bw[4];
                        const int m = biome_mix(w, wp, cx, cz, bb, bw);
                        if (m == 0) continue;
                        // Dry ground only (v22): a coastal cell's biome now reaches the sea
                        // round it, which grows nothing and would dilute the density.
                        if (layer0_height(cx, cz, std::sqrt(cx * cx + cz * cz) / wp.radius, w.l0) <= wp.sea_level) continue;
                        int dom = 0;
                        for (int k = 1; k < m; ++k) if (bw[k] > bw[dom]) dom = k;
                        fs.clear();
                        if (forage_at_cell(w, wp, table, static_cast<int>(s), ii, jj, fs)) {
                            out.forage_count[bb[dom]] += 1.0;
                            out.forage_patches += 1.0;
                            out.forage_plants += static_cast<double>(fs.size());
                        }
                        out.forage_area[bb[dom]] += cell * cell;
                    }
                }
            }
        }
    }

    // --- determinism hash ---
    // Layers 0 and 1 on a fixed grid, plus the layer-3 assignment. Quantised,
    // because the point is to catch a changed generator, not float noise.
    {
        uint64_t h = 0xCBF29CE484222325ull;
        uint64_t lh[6] = {0xCBF29CE484222325ull, 0xCBF29CE484222325ull,
                          0xCBF29CE484222325ull, 0xCBF29CE484222325ull,
                          0xCBF29CE484222325ull, 0xCBF29CE484222325ull};
        const int HG = 256;
        const float R = wp.radius, hstep = 2.0f * R / HG;
        for (int gj = 0; gj < HG; ++gj) {
            const float z = -R + (gj + 0.5f) * hstep;
            for (int gi = 0; gi < HG; ++gi) {
                const float x = -R + (gi + 0.5f) * hstep;
                const float rr = std::sqrt(x * x + z * z) / R;
                if (rr > 1.0f) continue;
                const float hh = layer0_height(x, z, rr, w.l0);
                const float dd = layer1_danger(x, z, rr, wp, w.s_dang);
                const float tt = terrain_height(w, wp, table, x, z, rr);
                h = fnv1a(h, static_cast<uint64_t>(static_cast<int64_t>(hh * 4096.0f)));
                h = fnv1a(h, static_cast<uint64_t>(static_cast<int64_t>(dd * 4096.0f)));
                h = fnv1a(h, static_cast<uint64_t>(static_cast<int64_t>(tt * 64.0f)));
                lh[0] = fnv1a(lh[0], static_cast<uint64_t>(static_cast<int64_t>(hh * 4096.0f)));
                lh[0] = fnv1a(lh[0], static_cast<uint64_t>(static_cast<int64_t>(dd * 4096.0f)));
                lh[0] = fnv1a(lh[0], static_cast<uint64_t>(static_cast<int64_t>(tt * 64.0f)));
                // Layer 6 at every 64th column, two depths each. The pin has
                // to cover the whole generator, and density is part of it now;
                // sampling every column in 3D would cost more than the rest of
                // the hash put together.
                if (((gi | gj) & 7) == 0) {
                    const float d1 = terrain_density(w, wp, table, x, tt - 20.0f, z);
                    const float d2 = terrain_density(w, wp, table, x, tt - 80.0f, z);
                    h = fnv1a(h, static_cast<uint64_t>(static_cast<int64_t>(d1 * 64.0f)));
                    h = fnv1a(h, static_cast<uint64_t>(static_cast<int64_t>(d2 * 64.0f)));
                    lh[0] = fnv1a(lh[0], static_cast<uint64_t>(static_cast<int64_t>(d1 * 64.0f)));
                    lh[0] = fnv1a(lh[0], static_cast<uint64_t>(static_cast<int64_t>(d2 * 64.0f)));
                }
            }
        }
        for (int i = 0; i < n; ++i) {
            h = fnv1a(h, static_cast<uint64_t>(biome[i] + 1));
            lh[1] = fnv1a(lh[1], static_cast<uint64_t>(biome[i] + 1));
        }

        // Layer 7 goes in by its buffer rather than by sampling. A grid sample
        // lands in a shaft about never, so the sampled part of this hash is
        // blind to the layer: adding the whole of it moved none of the eight
        // golden hashes, which would have left every entrance free to drift
        // through CI unnoticed.
        //
        // Quantised at 1/64 m to match the density samples above. That is far
        // coarser than an ULP and deliberately so -- the failure mode here is
        // not a position creeping, it is the walk's terminate-on-air test
        // flipping and the shaft going somewhere else entirely, which shows up
        // in metres.
        h = fnv1a(h, static_cast<uint64_t>(w.entrance_count));
        lh[2] = fnv1a(lh[2], static_cast<uint64_t>(w.entrance_count));
        // Placed caves add their identities (empty, nothing: the shipping
        // hash before v19 does not move).
        for (size_t m = 0; m < w.caves.size(); ++m) {
            h = fnv1a(h, static_cast<uint64_t>(w.caves[m].id));
            lh[2] = fnv1a(lh[2], static_cast<uint64_t>(w.caves[m].id));
        }
        for (size_t m = 0; m < w.entrances.size(); ++m) {
            const SeedWorld::EntranceSeg& e = w.entrances[m];
            h = fnv1a(h, static_cast<uint64_t>(static_cast<int64_t>(e.ax * 64.0f)));
            h = fnv1a(h, static_cast<uint64_t>(static_cast<int64_t>(e.ay * 64.0f)));
            h = fnv1a(h, static_cast<uint64_t>(static_cast<int64_t>(e.az * 64.0f)));
            h = fnv1a(h, static_cast<uint64_t>(static_cast<int64_t>(e.ra * 64.0f)));
            lh[2] = fnv1a(lh[2], static_cast<uint64_t>(static_cast<int64_t>(e.ax * 64.0f)));
        }
        // Layer 5b by its buffer too, for the same reason: a site is tens of
        // metres across and the grid samples every 156 m. In the entrances'
        // per-layer slot (2), which is "the buffers of small features".
        h = fnv1a(h, static_cast<uint64_t>(w.flats.size()));
        lh[2] = fnv1a(lh[2], static_cast<uint64_t>(w.flats.size()));
        for (size_t m = 0; m < w.flats.size(); ++m) {
            const SeedWorld::FlatSite& f = w.flats[m];
            const uint64_t q[5] = {
                static_cast<uint64_t>(f.id),
                static_cast<uint64_t>(static_cast<int64_t>(f.x * 64.0f)),
                static_cast<uint64_t>(static_cast<int64_t>(f.z * 64.0f)),
                static_cast<uint64_t>(static_cast<int64_t>(f.radius * 64.0f)),
                static_cast<uint64_t>(static_cast<int64_t>(f.level * 64.0f))};
            for (int k = 0; k < 5; ++k) { h = fnv1a(h, q[k]); lh[2] = fnv1a(lh[2], q[k]); }
        }
        // Layer 11 by its buffer, for layer 5b's reason -- and the measurement
        // is sharper than the estimate was. A site is tens of metres across
        // against a sample every 156 m, so the guess was that the samples
        // would mostly miss the layer. They do not: `--no-site-stamp` moves
        // the SAMPLED half on 8 of 8 seeds, because the trench kinds are
        // 180 m long and the craters 44 m across, which is a hundred thousand
        // square metres of moved ground a seed.
        //
        // The pin is still load-bearing, and this is the measurement that
        // says so: with the stamp off, the sampled half is IDENTICAL whether
        // the records exist or not (`--no-sites` against `--no-site-stamp`,
        // layer 0 the same on all 8 seeds) and only this buffer tells the two
        // worlds apart. What the samples cannot see is a site moving inside
        // its own footprint, changing kind, or ceasing to be placed at all --
        // which is the drift layer 7 was left open to before it was pinned.
        //
        // In the entrances' and flat sites' per-layer slot (2), "the buffers
        // of small features". Quantised at 1/64 m like the rest: the failure
        // this guards is a site moving to another cell or another kind, which
        // shows in metres, not a position creeping by an ULP.
        h = fnv1a(h, static_cast<uint64_t>(w.sites.size()));
        lh[2] = fnv1a(lh[2], static_cast<uint64_t>(w.sites.size()));
        for (size_t m = 0; m < w.sites.size(); ++m) {
            const SeedWorld::Site& st_s = w.sites[m];
            const uint64_t q[6] = {
                static_cast<uint64_t>(st_s.id),
                static_cast<uint64_t>(st_s.kind + 1),
                static_cast<uint64_t>(static_cast<int64_t>(st_s.x * 64.0f)),
                static_cast<uint64_t>(static_cast<int64_t>(st_s.z * 64.0f)),
                static_cast<uint64_t>(static_cast<int64_t>(st_s.level * 64.0f)),
                static_cast<uint64_t>(static_cast<int64_t>(st_s.floor_y * 64.0f))};
            for (int k = 0; k < 6; ++k) { h = fnv1a(h, q[k]); lh[2] = fnv1a(lh[2], q[k]); }
        }
        // A trench is a polyline and its vertices are the shape: two sites
        // with the same middle and different wanders are different ground.
        for (size_t m = 0; m < w.site_segs.size(); ++m) {
            const SeedWorld::SiteSeg& g = w.site_segs[m];
            const uint64_t q[2] = {
                static_cast<uint64_t>(static_cast<int64_t>(g.bx * 64.0f)),
                static_cast<uint64_t>(static_cast<int64_t>(g.bz * 64.0f))};
            for (int k = 0; k < 2; ++k) { h = fnv1a(h, q[k]); lh[2] = fnv1a(lh[2], q[k]); }
        }
        // The sites layers 8, 9 and 10 are pinned at: 24 land cells SPREAD
        // THROUGH THE DANGER RANGE, which is what makes the pin see the whole
        // world rather than one ring of it.
        //
        // It was the first 24 land cells by index, and scatter_cells emits
        // points centre-outward, so those sites sat at mean r 0.136 -- the
        // calm middle, measured. That was invisible while the calm middle was
        // also where things grow: 1141 trees and 99 plants a seed went into
        // the hash. Run the danger field the other way (ADR-015) and the same
        // sites land in rift and glacier, which plant almost nothing: 99
        // trees, and for layer 10, ZERO. A pin holding no instances pins
        // nothing, and the gate would have gone on saying PASS.
        //
        // Sorted by danger and sampled evenly, every band is represented
        // whichever way the field runs. This changes WHAT IS SAMPLED, not the
        // world: with the ADR-015 switches off, every reading validate prints
        // is identical to before it and only the hashes move.
        std::vector<int> pin_sites;
        {
            std::vector<int> cand;
            for (int i = 0; i < n; ++i) {
                if (biome[i] >= 0 && cells[i].mostly_land()) cand.push_back(i);
            }
            std::sort(cand.begin(), cand.end(), [&](int a, int b2) {
                if (cells[a].danger != cells[b2].danger) return cells[a].danger < cells[b2].danger;
                return a < b2;   // ties on index, so the order is the sort's and not the sorter's
            });
            const int want = 24;
            const int have = static_cast<int>(cand.size());
            for (int k = 0; k < want && have > 0; ++k) {
                const int at = have >= want ? (k * have) / want : (k % have);
                pin_sites.push_back(cand[at]);
            }
        }

        // Layer 8 by its instances, like layer 7: a tree is a few metres
        // across and the grid above samples every 156 m, so sampling would
        // be blind to it. A 64 m tile at each pin site, every tree's cell,
        // species, variant and placement. A flipped keep test shows up as a
        // tree appearing or vanishing, which moves the count and the
        // sequence alike.
        {
            const float cell = table.trees.cell;
            std::vector<TreeInstance> ts;
            for (size_t ps = 0; ps < pin_sites.size(); ++ps) {
                const int i = pin_sites[ps];
                const int ci = static_cast<int>(std::floor(w.pts[i].first / cell));
                const int cj = static_cast<int>(std::floor(w.pts[i].second / cell));
                ts.clear();
                // trees_in_cells, unrolled to keep each cell's reject reason:
                // same order (rows of j, then i), so the same trees in the
                // same sequence. The reasons go in the tile report.
                int why_count[TREE_REJECT_COUNT] = {0};
                for (int jj = cj - 8; jj < cj + 8; ++jj) {
                    for (int ii = ci - 8; ii < ci + 8; ++ii) {
                        TreeInstance t1;
                        int why = 0;
                        if (tree_at_cell(w, wp, table, ii, jj, t1, &why)) ts.push_back(t1);
                        ++why_count[why];
                    }
                }
                h = fnv1a(h, static_cast<uint64_t>(ts.size()));
                lh[3] = fnv1a(lh[3], static_cast<uint64_t>(ts.size()));
                for (size_t m = 0; m < ts.size(); ++m) {
                    const TreeInstance& t = ts[m];
                    lh[3] = fnv1a(lh[3], static_cast<uint64_t>(t.id));
                    lh[3] = fnv1a(lh[3], static_cast<uint64_t>(static_cast<int64_t>(t.y * 64.0f)));
                    if (out.tree_dump.size() < 2400) {
                        // Bit patterns, not printed floats: the question is
                        // whether two builds agree to the bit, and where not.
                        uint32_t bx, by, bz, bh;
                        std::memcpy(&bx, &t.x, 4); std::memcpy(&by, &t.y, 4);
                        std::memcpy(&bz, &t.z, 4); std::memcpy(&bh, &t.height, 4);
                        char line[160];
                        std::snprintf(line, sizeof line, "      tile %d tree %08x sp %u var %u x %08x y %08x z %08x h %08x\n",
                                      int(ps), t.id, unsigned(t.species), unsigned(t.variant), bx, by, bz, bh);
                        out.tree_dump += line;
                    }
                    h = fnv1a(h, static_cast<uint64_t>(t.id));
                    h = fnv1a(h, (static_cast<uint64_t>(t.species) << 16) | t.variant);
                    h = fnv1a(h, static_cast<uint64_t>(static_cast<int64_t>(t.x * 64.0f)));
                    h = fnv1a(h, static_cast<uint64_t>(static_cast<int64_t>(t.y * 64.0f)));
                    h = fnv1a(h, static_cast<uint64_t>(static_cast<int64_t>(t.z * 64.0f)));
                    h = fnv1a(h, static_cast<uint64_t>(static_cast<int64_t>(t.height * 64.0f)));
                    h = fnv1a(h, static_cast<uint64_t>(static_cast<int64_t>(t.yaw01 * 4096.0f)));
                }
                out.golden_trees += static_cast<int>(ts.size());
                {
                    uint64_t th = 0xCBF29CE484222325ull;
                    for (size_t m = 0; m < ts.size(); ++m) {
                        uint32_t bx, by, bz, bh;
                        std::memcpy(&bx, &ts[m].x, 4); std::memcpy(&by, &ts[m].y, 4);
                        std::memcpy(&bz, &ts[m].z, 4); std::memcpy(&bh, &ts[m].height, 4);
                        th = fnv1a(th, ts[m].id);
                        th = fnv1a(th, (uint64_t(bx) << 32) | by);
                        th = fnv1a(th, (uint64_t(bz) << 32) | bh);
                        th = fnv1a(th, (uint64_t(ts[m].species) << 16) | ts[m].variant);
                    }
                    char line[256];
                    int at = std::snprintf(line, sizeof line, "      tile %2d at cell (%d, %d): %3zu trees, %016llx, by outcome",
                                           int(ps), ci, cj, ts.size(), static_cast<unsigned long long>(th));
                    for (int r = 0; r < TREE_REJECT_COUNT && at < 240; ++r)
                        at += std::snprintf(line + at, sizeof line - at, " %d", why_count[r]);
                    out.tile_dump += line;
                    out.tile_dump += "\n";
                }
            }
        }
        // Layer 9 by its instances, as layer 8: at the same pin sites,
        // boulders over a 64 m tile and outcrops over 3 x 3 of their
        // cells. Each pinned rock's ground must also be air over rock: the
        // bisection put it there, and a sign error would bury or float it.
        if (table.rocks.present) {
            std::vector<RockInstance> rs;
            for (size_t ps = 0; ps < pin_sites.size(); ++ps) {
                const int i = pin_sites[ps];
                for (size_t kind = 0; kind < table.rocks.kinds.size(); ++kind) {
                    const RockKind& rc = table.rocks.kinds[kind];
                    const int half = rc.cell >= 32.0f ? 1 : static_cast<int>(std::ceil(32.0f / rc.cell));
                    const int ci = static_cast<int>(std::floor(w.pts[i].first / rc.cell));
                    const int cj = static_cast<int>(std::floor(w.pts[i].second / rc.cell));
                    rs.clear();
                    rocks_in_cells(w, wp, table, static_cast<int>(kind), ci - half, cj - half, ci + half, cj + half, rs);
                    h = fnv1a(h, static_cast<uint64_t>(rs.size()));
                    lh[4] = fnv1a(lh[4], static_cast<uint64_t>(rs.size()));
                    for (size_t m = 0; m < rs.size(); ++m) {
                        const RockInstance& rk = rs[m];
                        const uint64_t q[6] = {
                            static_cast<uint64_t>(rk.id),
                            (static_cast<uint64_t>(rk.variant) << 16) | rk.biome,
                            static_cast<uint64_t>(static_cast<int64_t>(rk.x * 64.0f)),
                            static_cast<uint64_t>(static_cast<int64_t>(rk.y * 64.0f)),
                            static_cast<uint64_t>(static_cast<int64_t>(rk.z * 64.0f)),
                            static_cast<uint64_t>(static_cast<int64_t>(rk.size * 64.0f))};
                        for (int k = 0; k < 6; ++k) { h = fnv1a(h, q[k]); lh[4] = fnv1a(lh[4], q[k]); }
                        h = fnv1a(h, static_cast<uint64_t>(static_cast<int64_t>(rk.yaw01 * 4096.0f)));
                        const float gy = rk.ground;
                        if (terrain_density(w, wp, table, rk.x, gy + 0.05f, rk.z) > 0.0f ||
                            terrain_density(w, wp, table, rk.x, gy - 0.05f, rk.z) <= 0.0f) ++out.rocks_unseated;
                    }
                    out.golden_rocks += static_cast<int>(rs.size());
                }
            }
        }
        // Layer 10 by its instances, as layers 8 and 9: at the same pin
        // sites, 5 x 5 cells of each species. A plant is a few
        // decimetres across; the hash grid can never see one. Each pinned
        // plant's ground must be air over rock, as a rock's must.
        if (table.forage.present) {
            std::vector<ForageInstance> fs;
            for (size_t ps = 0; ps < pin_sites.size(); ++ps) {
                const int i = pin_sites[ps];
                for (size_t sp = 0; sp < table.forage.species.size(); ++sp) {
                    const float cell = table.forage.species[sp].cell;
                    const int ci = static_cast<int>(std::floor(w.pts[i].first / cell));
                    const int cj = static_cast<int>(std::floor(w.pts[i].second / cell));
                    fs.clear();
                    forage_in_cells(w, wp, table, static_cast<int>(sp), ci - 2, cj - 2, ci + 3, cj + 3, fs);
                    h = fnv1a(h, static_cast<uint64_t>(fs.size()));
                    lh[5] = fnv1a(lh[5], static_cast<uint64_t>(fs.size()));
                    for (size_t m = 0; m < fs.size(); ++m) {
                        const ForageInstance& f = fs[m];
                        const uint64_t q[6] = {
                            static_cast<uint64_t>(f.id),
                            (static_cast<uint64_t>(f.variant) << 16) | f.species,
                            static_cast<uint64_t>(static_cast<int64_t>(f.x * 64.0f)),
                            static_cast<uint64_t>(static_cast<int64_t>(f.y * 64.0f)),
                            static_cast<uint64_t>(static_cast<int64_t>(f.z * 64.0f)),
                            static_cast<uint64_t>(static_cast<int64_t>(f.yaw01 * 4096.0f))};
                        for (int k = 0; k < 6; ++k) { h = fnv1a(h, q[k]); lh[5] = fnv1a(lh[5], q[k]); }
                        if (terrain_density(w, wp, table, f.x, f.y + 0.05f, f.z) > 0.0f ||
                            terrain_density(w, wp, table, f.x, f.y - 0.05f, f.z) <= 0.0f) {
                            ++out.forage_unseated;
                            std::fprintf(stderr, "  forage unseated: seed %llu species %d at (%.2f, %.3f, %.2f), density +5 cm %.4f, -5 cm %.4f\n",
                                         static_cast<unsigned long long>(world_seed), static_cast<int>(f.species), f.x, f.y, f.z,
                                         terrain_density(w, wp, table, f.x, f.y + 0.05f, f.z),
                                         terrain_density(w, wp, table, f.x, f.y - 0.05f, f.z));
                        }
                    }
                    out.golden_forage += static_cast<int>(fs.size());
                }
            }
        }
        out.hash = h;
        for (int k = 0; k < 6; ++k) out.layer_hash[k] = lh[k];
        // Rivers by their buffer, NOT in the pinned hash: a diagnostic. The
        // grid samples every 78 m and can miss a channel 38 m wide.
        {
            uint64_t rh = 0xCBF29CE484222325ull;
            for (size_t m = 0; m < w.rivers.size(); ++m) {
                const SeedWorld::RiverSeg& r = w.rivers[m];
                uint32_t b[6];
                std::memcpy(&b[0], &r.ax, 4); std::memcpy(&b[1], &r.az, 4);
                std::memcpy(&b[2], &r.bx, 4); std::memcpy(&b[3], &r.bz, 4);
                std::memcpy(&b[4], &r.width, 4); std::memcpy(&b[5], &r.depth, 4);
                for (int k = 0; k < 6; ++k) rh = fnv1a(rh, b[k]);
            }
            out.river_hash = rh;
            out.river_count = static_cast<int>(w.rivers.size());
        }
    }

    // Layer 5b: every site's pad must be level, and its shoulder a slope a
    // player can walk. Sixteen directions, sampled through terrain_height --
    // the function everything else reads -- not the stored level.
    {
        out.flat_by_biome.assign(table.size(), 0);
        out.flat_count = static_cast<int>(w.flats.size());
        const float c1 = 0.92387953f, s1 = 0.38268343f, dg = 0.70710678f;
        const float dx16[16] = {1.0f, c1, dg, s1, 0.0f, -s1, -dg, -c1, -1.0f, -c1, -dg, -s1, 0.0f, s1, dg, c1};
        const float dz16[16] = {0.0f, s1, dg, c1, 1.0f, c1, dg, s1, 0.0f, -s1, -dg, -c1, -1.0f, -c1, -dg, -s1};
        const float R = wp.radius;
        auto hat = [&](float x, float z) {
            return terrain_height(w, wp, table, x, z, std::sqrt(x * x + z * z) / R);
        };
        double rsum = 0.0;
        for (size_t m = 0; m < w.flats.size(); ++m) {
            const SeedWorld::FlatSite& f = w.flats[m];
            if (f.biome >= 0 && static_cast<size_t>(f.biome) < table.size()) ++out.flat_by_biome[static_cast<size_t>(f.biome)];
            rsum += f.radius;
            const float hc = hat(f.x, f.z);
            float lo = hc, hi = hc;
            for (int a = 0; a < 16; ++a) {
                for (int ring = 1; ring <= 2; ++ring) {
                    const float rr = f.radius * (ring == 1 ? 0.5f : 0.98f);
                    const float h = hat(f.x + dx16[a] * rr, f.z + dz16[a] * rr);
                    lo = std::min(lo, h);
                    hi = std::max(hi, h);
                }
                // The shoulder in eight steps, plus one past it.
                float prev = hat(f.x + dx16[a] * f.radius, f.z + dz16[a] * f.radius);
                const float step = f.shoulder / 8.0f;
                for (int k = 1; k <= 9; ++k) {
                    const float rr = f.radius + step * static_cast<float>(k);
                    const float h = hat(f.x + dx16[a] * rr, f.z + dz16[a] * rr);
                    const float g = std::fabs(h - prev) / step;
                    if (g > out.flat_worst_rim) out.flat_worst_rim = g;
                    prev = h;
                }
            }
            if (hi - lo > out.flat_worst_pad) out.flat_worst_pad = hi - lo;
            {
                float lo3 = 1.0e9f, hi3 = -1.0e9f;
                for (int a = 0; a < 16; a += 2) {
                    for (int ring = 0; ring <= 2; ++ring) {
                        const float rr = f.radius * 0.49f * static_cast<float>(ring);
                        const float px = f.x + dx16[a] * rr, pz = f.z + dz16[a] * rr;
                        const float base = hat(px, pz);
                        float found = base;
                        float prev = terrain_density(w, wp, table, px, base + 40.0f, pz);
                        for (int st2 = 1; st2 <= 240; ++st2) {
                            const float y = base + 40.0f - 60.0f * static_cast<float>(st2) / 240.0f;
                            const float dv = terrain_density(w, wp, table, px, y, pz);
                            if (prev <= 0.0f && dv > 0.0f) { found = y; break; }
                            prev = dv;
                        }
                        lo3 = std::min(lo3, found);
                        hi3 = std::max(hi3, found);
                    }
                }
                if (hi3 > -1.0e8f && hi3 - lo3 > out.flat_worst_3d) out.flat_worst_3d = hi3 - lo3;
            }
        }
        out.flat_mean_radius = w.flats.empty() ? 0.0f : static_cast<float>(rsum / w.flats.size());
    }

    // --- layer 11 (ADR-015 decision 6) --------------------------------------
    // Every kind meets its count; boss kinds meet their spread; nothing
    // overlaps a channel, a flat site or another site; a pad or a sunken
    // floor is level to the same 2 cm layer 5b's pads are asserted to; and
    // the two sea tests hold, because water is a half-space and a crater
    // whose floor dips under sea level fills with seawater.
    {
        const worldgen::SiteTable& sit = table.sites;
        const size_t nk = sit.kinds.size();
        out.site_by_kind.assign(nk, 0);
        out.site_relax.assign(nk, 0);
        out.site_on_home.assign(nk, 0);
        out.site_nearest_foot.assign(nk, -1.0f);
        out.site_count = static_cast<int>(w.sites.size());
        const float R = wp.radius;
        const float sea = table.sea_level;
        const float c1 = 0.92387953f, s1 = 0.38268343f, dg = 0.70710678f;
        const float dx16[16] = {1.0f, c1, dg, s1, 0.0f, -s1, -dg, -c1, -1.0f, -c1, -dg, -s1, 0.0f, s1, dg, c1};
        const float dz16[16] = {0.0f, s1, dg, c1, 1.0f, c1, dg, s1, 0.0f, -s1, -dg, -c1, -1.0f, -c1, -dg, -s1};
        auto hat = [&](float x, float z) {
            return terrain_height(w, wp, table, x, z, std::sqrt(x * x + z * z) / R);
        };
        out.site_short_seed.assign(nk, 0);
        for (size_t k = 0; k < nk; ++k) out.site_relax[k] = k < w.site_relax.size() ? w.site_relax[k] : 0;

        std::vector<int> comp;
        int comp_n = 0;
        land_components(w, comp, comp_n);
        const SpawnPoint sp = find_spawn(w, wp, table);
        const int home = landmass_at(w, comp, sp.x, sp.z);

        for (size_t m = 0; m < w.sites.size(); ++m) {
            const SeedWorld::Site& si = w.sites[m];
            const worldgen::SiteKind& kd = sit.kinds[static_cast<size_t>(si.kind)];
            ++out.site_by_kind[static_cast<size_t>(si.kind)];
            const float shoulder = (kd.radius_m * kd.shoulder > kd.shoulder_min_m)
                                 ? kd.radius_m * kd.shoulder : kd.shoulder_min_m;
            const float outer = kd.radius_m + shoulder;

            // ON FOOT from the spawn: a reading, not an assertion. Decision 6
            // places by BIOME and never by landmass, and `spread` actively
            // pushes a kind's sites apart -- which over 32 landmasses a seed
            // means pushing them onto different islands. If a tier-2 kind
            // comes out at a fraction of a site a seed within walking
            // distance, that is a progression stall and it should be visible
            // here rather than discovered in phase 6.
            if (landmass_at(w, comp, si.x, si.z) == home) {
                ++out.site_on_home[static_cast<size_t>(si.kind)];
                const float dx = si.x - sp.x, dz = si.z - sp.z;
                const float d = std::sqrt(dx * dx + dz * dz);
                float& best = out.site_nearest_foot[static_cast<size_t>(si.kind)];
                if (best < 0.0f || d < best) best = d;
            }

            // Nothing overlaps a flat site. (A channel was refused too until
            // v48; layer 5's channels are dry valleys now.)
            if (flat_site_at(w, si.x, si.z, outer) >= 0) ++out.site_flat_fails;

            // ... nor another site. Measured between FOOTPRINTS, which is
            // what the placement rule means by spacing.
            for (size_t q = m + 1; q < w.sites.size(); ++q) {
                const SeedWorld::Site& o = w.sites[q];
                const worldgen::SiteKind& ok = sit.kinds[static_cast<size_t>(o.kind)];
                const float osh = (ok.radius_m * ok.shoulder > ok.shoulder_min_m)
                                ? ok.radius_m * ok.shoulder : ok.shoulder_min_m;
                // The EXACT gap between the two shapes, the same predicate
                // the placement refuses on. Measured by sampling endpoints
                // first, which let a disc against the middle of a trench
                // through -- and worse, made this guard agree with the rule
                // by sharing its mistake.
                const float d = site_gap(w, si, o);
                if (d < outer + ok.radius_m + osh) {
                    ++out.site_overlaps;
                    if (out.site_overlap_pair.empty()) {
                        char q[96];
                        std::snprintf(q, sizeof(q), "%s(%.0f,%.0f,seg %d)/%s(%.0f,%.0f,seg %d) %.1f m apart, need %.1f",
                                      sit.kinds[static_cast<size_t>(si.kind)].name.c_str(),
                                      si.x, si.z, si.seg_count,
                                      ok.name.c_str(), o.x, o.z, o.seg_count,
                                      d, outer + ok.radius_m + osh);
                        out.site_overlap_pair = q;
                    }
                }
            }

            // THE LIP. `mean - depth` balances cut and fill and can leave
            // the downhill rim of a sunken site standing ABOVE its floor --
            // a terrace you step down off rather than a pit you walk into,
            // and on a drowned kind part of the stamp can be dry while the
            // mean says it is wet. `min - depth` puts the floor under
            // everything the footprint sampled. This measures the claim:
            // how far the ground just outside the footprint sits BELOW the
            // floor, over every sunken kind.
            if (kd.stamp == worldgen::SITE_STAMP_SUNKEN ||
                kd.stamp == worldgen::SITE_STAMP_TRENCH) {
                for (int a = 0; a < 16; ++a) {
                    const float h = hat(si.x + dx16[a] * outer, si.z + dz16[a] * outer);
                    const float below = si.floor_y - h;
                    if (below > out.site_lip_m) out.site_lip_m = below;
                    if (below > 0.05f) ++out.site_lip_n;
                    ++out.site_lip_of;
                }
            }

            // The sea tests, on the FLOOR the stamp cuts.
            if (kd.needs.above_sea_m > -1.0e8f && si.floor_y < sea + kd.needs.above_sea_m)
                ++out.site_wet_fails;
            if (kd.needs.below_sea_m > -1.0e8f && si.floor_y > sea - kd.needs.below_sea_m)
                ++out.site_drowned_fails;

            // Level to 2 cm, through terrain_height -- the function everything
            // else reads -- and then AGAIN in 3D, which decision 6 calls
            // unmeasured: terrain_density adds layer 6's overhang term ON TOP
            // of a stamped height, so a pad level in the heightfield can still
            // be lumpy where a player would stand on it.
            if (kd.stamp == worldgen::SITE_STAMP_PAD || kd.stamp == worldgen::SITE_STAMP_SUNKEN) {
                const float hc = hat(si.x, si.z);
                float lo = hc, hi = hc;
                for (int a = 0; a < 16; ++a) {
                    for (int ring = 1; ring <= 2; ++ring) {
                        const float rr = kd.radius_m * (ring == 1 ? 0.5f : 0.98f);
                        const float h = hat(si.x + dx16[a] * rr, si.z + dz16[a] * rr);
                        lo = std::min(lo, h);
                        hi = std::max(hi, h);
                    }
                }
                if (hi - lo > out.site_worst_pad) out.site_worst_pad = hi - lo;

                // The 3D surface over the same pad: march down from well
                // above and take the first sign change in terrain_density.
                float lo3 = 1.0e9f, hi3 = -1.0e9f;
                for (int a = 0; a < 16; a += 2) {
                    for (int ring = 0; ring <= 2; ++ring) {
                        const float rr = kd.radius_m * 0.49f * static_cast<float>(ring);
                        const float px = si.x + dx16[a] * rr, pz = si.z + dz16[a] * rr;
                        const float base = hat(px, pz);
                        float found = base;
                        float prev = terrain_density(w, wp, table, px, base + 40.0f, pz);
                        for (int st2 = 1; st2 <= 240; ++st2) {
                            const float y = base + 40.0f - 60.0f * static_cast<float>(st2) / 240.0f;
                            const float dv = terrain_density(w, wp, table, px, y, pz);
                            if (prev <= 0.0f && dv > 0.0f) { found = y; break; }
                            prev = dv;
                        }
                        lo3 = std::min(lo3, found);
                        hi3 = std::max(hi3, found);
                    }
                }
                if (hi3 > -1.0e8f && hi3 - lo3 > out.site_worst_3d) out.site_worst_3d = hi3 - lo3;
            }
        }

        for (size_t k = 0; k < nk; ++k)
            if (sit.kinds[k].per_km2 <= 0.0f && out.site_by_kind[k] < sit.kinds[k].count_min) {
                out.site_short_seed[k] = 1;
                std::fprintf(stderr, "  sites: seed %llu placed %d %s of %d\n",
                             static_cast<unsigned long long>(world_seed), out.site_by_kind[k],
                             sit.kinds[k].name.c_str(), sit.kinds[k].count_min);
            }

        // The spread, measured ONLY where the placement did not relax it: a
        // count met by dropping `spread` is a count check passing while it
        // defeats the spread check standing beside it.
        for (size_t k = 0; k < nk; ++k) {
            if (sit.kinds[k].spread_cos >= 1.0f || out.site_relax[k] >= 1) continue;
            for (size_t m = 0; m < w.sites.size(); ++m) {
                if (w.sites[m].kind != static_cast<int>(k)) continue;
                const float ra = std::sqrt(w.sites[m].x * w.sites[m].x + w.sites[m].z * w.sites[m].z);
                if (ra <= 0.0f) continue;
                for (size_t q = m + 1; q < w.sites.size(); ++q) {
                    if (w.sites[q].kind != static_cast<int>(k)) continue;
                    const float rb = std::sqrt(w.sites[q].x * w.sites[q].x + w.sites[q].z * w.sites[q].z);
                    if (rb <= 0.0f) continue;
                    const float dot = (w.sites[m].x * w.sites[q].x + w.sites[m].z * w.sites[q].z) / (ra * rb);
                    if (dot > sit.kinds[k].spread_cos) ++out.site_spread_fails;
                }
            }
        }

        // Decision 6's own guarantee: a satyr shrine within its anchor of the
        // spawn, on the spawn's landmass. The kinds that ask for it say so.
        out.site_anchor_d.assign(nk, -1.0f);
        for (size_t k = 0; k < nk; ++k) {
            if (!sit.kinds[k].anchor_spawn) continue;
            float best = -1.0f, best_home = -1.0f;
            for (size_t m = 0; m < w.sites.size(); ++m) {
                if (w.sites[m].kind != static_cast<int>(k)) continue;
                const float dx = w.sites[m].x - sp.x, dz = w.sites[m].z - sp.z;
                const float d = std::sqrt(dx * dx + dz * dz);
                if (best < 0.0f || d < best) best = d;
                if (landmass_at(w, comp, w.sites[m].x, w.sites[m].z) != home) continue;
                if (best_home < 0.0f || d < best_home) best_home = d;
            }
            if (best_home < 0.0f) ++out.site_shrine_offshore;
            // WHAT THE MECHANISM GUARANTEES is a shrine on the spawn's OWN
            // LANDMASS, because it is picked from the spawn: that is by
            // construction and is asserted. The 1.5 km is decision 6's
            // target, and the pick widens past it when the ground near the
            // spawn holds no candidate -- so the distance is reported, with a
            // bound at twice the anchor that a regression would break.
            // The worst over every anchored kind, not the last one's: the
            // tablet's 32 m was reported in place of the shrine's own worst.
            if (best > out.site_shrine_m) out.site_shrine_m = best;
            out.site_anchor_d[k] = best;
            if (best < 0.0f) ++out.site_shrine_none;
            if (best < 0.0f || best > sit.kinds[k].anchor_max_m) ++out.site_shrine_far;
            if (best > 2.0f * sit.kinds[k].anchor_max_m) ++out.site_shrine_wild;
        }

        // The two site-bound ore kinds: inside their site, and tin below the
        // sea. Decision 5's own exceptions, and the whole reason they waited
        // for this phase rather than being approximated.
        for (size_t kind = 0; kind < table.rocks.kinds.size(); ++kind) {
            const worldgen::RockKind& rc = table.rocks.kinds[kind];
            if (rc.site < 0) continue;
            std::vector<RockInstance> rocks;
            for (size_t m = 0; m < w.sites.size(); ++m) {
                if (w.sites[m].kind != rc.site) continue;
                const int ci = static_cast<int>(std::floor(w.sites[m].x / rc.cell));
                const int cj = static_cast<int>(std::floor(w.sites[m].z / rc.cell));
                const int reach = static_cast<int>(std::ceil(60.0f / rc.cell)) + 1;
                for (int j = cj - reach; j <= cj + reach; ++j) {
                    for (int i = ci - reach; i <= ci + reach; ++i) {
                        RockInstance one;
                        if (!rock_at_cell(w, wp, table, static_cast<int>(kind), i, j, one)) continue;
                        if (site_distance_at(w, table, one.x, one.z, rc.site, -3.4e38f) > rc.site_margin_m + 0.01f)
                            ++out.site_ore_fails;
                        if (rc.below_sea_m > 0.0f && one.y > sea - rc.below_sea_m) ++out.site_ore_fails;
                    }
                }
            }
        }
    }

    // Spearman over biomes that got cells.
    {
        std::vector<int> idx;
        // Over the rows the DANGER field places. A row placed by geometry
        // (ADR-021's mountain row, which stands wherever a massif does,
        // near the start included) has no radial order to keep.
        for (size_t b = 0; b < nb; ++b)
            if (count[b] > 0 && !table[b].placed_by_geometry()) idx.push_back(static_cast<int>(b));
        const int m = static_cast<int>(idx.size());
        if (m >= 3) {
            std::vector<int> ra(m), rb(m);
            std::vector<int> ord(m);
            for (int i = 0; i < m; ++i) ord[i] = i;
            std::sort(ord.begin(), ord.end(), [&](int a, int b2) {
                return table[idx[a]].danger_preferred < table[idx[b2]].danger_preferred; });
            for (int i = 0; i < m; ++i) ra[ord[i]] = i;
            for (int i = 0; i < m; ++i) ord[i] = i;
            std::sort(ord.begin(), ord.end(), [&](int a, int b2) {
                return mean_na[idx[a]] < mean_na[idx[b2]]; });
            for (int i = 0; i < m; ++i) rb[ord[i]] = i;
            double d2 = 0.0;
            for (int i = 0; i < m; ++i) { const double d = ra[i] - rb[i]; d2 += d * d; }
            out.spearman = static_cast<float>(1.0 - 6.0 * d2 / (static_cast<double>(m) * (static_cast<double>(m) * m - 1.0)));
        } else {
            out.spearman = 0.0f;
        }
    }

    // Patch stats: connected components of same-biome land cells.
    {
        std::vector<char> seen(n, 0);
        std::vector<int> stack;
        int comps = 0, comp_cells = 0;
        double comp_area = 0.0;
        for (int i = 0; i < n; ++i) {
            if (seen[i] || biome[i] < 0) continue;
            ++comps;
            stack.push_back(i);
            seen[i] = 1;
            while (!stack.empty()) {
                const int c = stack.back(); stack.pop_back();
                ++comp_cells;
                comp_area += cells[c].land_area;
                for (int k = graph.offset[c]; k < graph.offset[c + 1]; ++k) {
                    const int nb2 = graph.list[k];
                    if (!seen[nb2] && biome[nb2] == biome[c]) { seen[nb2] = 1; stack.push_back(nb2); }
                }
            }
        }
        if (comps > 0) {
            out.mean_patch_cells = static_cast<float>(comp_cells) / comps;
            out.mean_patch_km2   = static_cast<float>(comp_area / comps / 1.0e6);
        }
    }

    return out;
}

// --- aggregate over seeds --------------------------------------------------
struct Summary {
    int seeds = 0;
    int presence_failures = 0;
    int quota_failures = 0;      // max rel err > 0.10
    int radial_failures = 0;     // the ordering does not run the configured way
    int land_failures = 0;       // |land - 0.55| > 0.05
    int adjacency_failures = 0;  // seeds with >= 1 authored-rule violation
    int taper_failures = 0;      // land past r = 0.95, or a rim above the void
    int home_failures = 0;       // spawn landmass too small to be playable
    int boat_failures = 0;       // a biome unreachable even by sea
    // --- ADR-015 phase 1 ---
    int   spawn_strict_n = 0, spawn_relaxed_out_n = 0;
    int   spawn_relax_hist[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    int   spawn_bind[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    float mean_spawn_dist = 0.0f;
    int   wall_failures = 0;       // a gap in the ring, or an outside tier inside it
    int   wall_tier_breaks = 0;
    int   wall_gaps = 0;
    float mean_r_wall = 0.0f, min_r_wall = 2.0f, max_r_wall = 0.0f;
    float mean_wall_outside = 0.0f;
    float mean_wall_pocket = 0.0f, min_wall_pocket = 2.0f, max_wall_pocket = 0.0f;
    float min_wall_rise = 1.0e9f, min_wall_abs = 1.0e9f;
    float face_lod_worst = 0.0f;   // v29: worst LOD disagreement on the face, voxels
    int   face_probes = 0;
    float talus_rise_max = 0.0f, talus_grade_max = 0.0f;   // v30
    float talus_lod_worst = 0.0f, talus_bump_max = 0.0f;
    int   talus_probes = 0;
    float mean_centre_share = 0.0f, min_centre_share = 2.0f;
    float wall_target = 0.0f;      // the share of land the solve aimed to leave outside
    int spawn_failures = 0;      // no spawn, not coastal, or not calmest
    int slope_failures = 0;      // under 60% of land walkable
    int lod_failures = 0;        // a LOD disagreeing by more than its voxel
    float max_lod_worst = 0.0f;
    int   seam_failures = 0;     // a blend step over 5 cm anywhere measured
    float max_seam_h = 0.0f, max_seam_t = 0.0f;
    long  seam_crossings = 0;
    int   cover_failures = 0;    // a seed with dry land no land cell reaches
    long  cover_dry = 0, cover_bare = 0;
    float max_cover_bare = 0.0f; // worst seed's share of dry land uncovered
    float mean_cave_fraction = 0.0f, mean_overhang_cols = 0.0f;
    int river_failures = 0;      // no rivers, or one that climbs or never reaches the sea
    int river_none = 0, river_climb = 0, river_stranded = 0;   // which of the three, by seed
    float mean_river_segments = 0.0f;
    int   entrance_failures = 0;
    int   entrance_mouths_sealed = 0, entrance_segs_pinched = 0;
    int   min_entrance_trunks = 1 << 30;
    float mean_entrance_trunks = 0.0f, mean_entrance_reach = 0.0f;
    std::vector<int> cave_cells, cave_filled, cave_count;   // placed caves, summed over seeds
    int   caves_built = 0;
    int   caves_breached = 0;
    bool  placed_caves = false;
    std::vector<double> tree_per_ha;  // per biome, mean over seeds that have it
    std::vector<int>    tree_seeds;   // seeds each biome appeared in
    int   tree_failures = 0;          // set after the loop; see the trees check
    float tree_spearman = 0.0f;
    int   tree_bare_seeds = 0;        // seeds where a treed biome grew nothing
    float mean_golden_trees = 0.0f;
    std::vector<std::vector<double> > rock_per_ha;  // per kind and biome, mean over seeds that have it
    std::vector<std::vector<int> >    rock_seeds;
    std::vector<std::vector<double> > rock_total;   // per kind and biome, instances over every seed
    int   rock_thin = 0;              // traces too thinly sampled to judge
    int   rock_failures = 0;
    int   rocks_unseated = 0;
    float mean_golden_rocks = 0.0f;
    std::vector<double> forage_per_km2;  // patches per biome, mean over seeds that have it
    std::vector<int>    forage_seeds;
    double forage_plants_per_patch = 0.0;
    int   forage_failures = 0;
    int   forage_unseated = 0;
    float mean_golden_forage = 0.0f;
    std::vector<double> flat_per_seed;  // per biome, mean sites a seed
    double mean_flats = 0.0;
    float  flat_worst_pad = 0.0f, flat_worst_rim = 0.0f, flat_mean_radius = 0.0f;
    float  flat_worst_3d = 0.0f;
    // Layer 11.
    std::vector<double> site_per_seed, site_home_per_seed, site_relaxed;
    std::vector<float>  site_foot_near;      // nearest on foot, over the seeds that had one
    std::vector<int>    site_foot_seeds, site_short;
    std::vector<std::vector<float> > site_anchor_ds;   // per kind, every seed's distance from the spawn
    double mean_sites = 0.0;
    int    site_failures = 0;
    int    site_overlaps = 0, site_spacing_fails = 0, site_spread_fails = 0;
    int    site_river_fails = 0, site_flat_fails = 0;
    int    site_wet_fails = 0, site_drowned_fails = 0, site_ore_fails = 0;
    int    site_shrine_far = 0, site_shrine_none = 0, site_shrine_wild = 0, site_shrine_offshore = 0;
    std::string site_overlap_pair;
    float  site_shrine_max = 0.0f;
    float  site_worst_pad = 0.0f, site_worst_3d = 0.0f, site_lip_m = 0.0f;
    long   site_lip_n = 0, site_lip_of = 0;
    int    flat_failures = 0;
    // Layer 0 prototype readings, all measured and none asserted.
    float mean_raw_land = 0.0f, max_raw_land = 0.0f, mean_knee_land = 0.0f, max_knee_land = 0.0f;
    float mean_knee_ms = 0.0f, max_knee_ms = 0.0f;
    float mean_reach = 0.0f, min_reach = 2.0f, max_reach = 0.0f;
    double ring_land[5] = {0, 0, 0, 0, 0}, ring_cells[5] = {0, 0, 0, 0, 0}, ring_mass[5] = {0, 0, 0, 0, 0};
    // ADR-021 decision 4 (revised): the mountains.
    int    mt_seeds = 0, mt_failures = 0, mt_short = 0, mt_low = 0, mt_lod_fail = 0;
    int    mt_near_hist[5] = {0, 0, 0, 0, 0};
    int    mt_true_idx[4] = {0, 0, 0, 0}, mt_true_quad[4] = {0, 0, 0, 0};
    double mt_parents = 0.0, mt_count = 0.0, mt_cliff = 0.0, mt_share = 0.0;
    float  mt_lod = 0.0f, mt_cand_min = 1.0e9f, mt_prom_lo = 1.0e9f, mt_prom_hi = 0.0f;
    float mean_shelf_km2 = 0.0f, max_shelf_km2 = 0.0f;
    int   reach_biome_hist[16] = {0};   // seeds by biomes reachable on foot
    int   reach_all_biomes = 0;         // seeds where every present biome is reachable
    float min_rsize = 1e30f, max_rsize = 0.0f, min_rmean = 1e30f, max_rmean = -1e30f;
    float min_ramp = 1e30f, max_ramp = -1e30f;
    float min_home_share = 2.0f;     // islandness: measured, not asserted
    float mean_home_share = 0.0f;
    float mean_landmasses = 0.0f;
    int   max_landmasses = 0;
    int   min_home_cells = 1 << 30;
    float min_slope_gentle = 2.0f;
    float mean_cells = 0, mean_land_cells = 0, mean_land_frac = 0;
    float min_land_frac = 2.0f, max_land_frac = -1.0f, sd_land_frac = 0.0f;
    float mean_quota_err = 0, max_quota_err = 0, p95_quota_err = 0;
    int   worst_quota_biome = -1;
    float worst_quota_signed = 0.0f;
    float mean_spearman = 0, min_spearman = 2.0f, max_spearman = -2.0f;
    float mean_patch_cells = 0, mean_patch_km2 = 0;
    float mean_relaxed = 0, mean_overflow = 0;
    float mean_candidates = 0;
    double start_land = 0, start_calm = 0, start_far = 0;
    int    start_far_seeds = 0;    // seeds with any tier 3+ cell within 2 km
};

static Summary run(int nseeds, const WorldParams& wp, const ArchetypeTable& table, const AssignParams& ap) {
    std::vector<SeedResult> results(nseeds);
    unsigned nthreads = std::thread::hardware_concurrency();
    if (nthreads == 0) nthreads = 4;
    nthreads = std::min<unsigned>(nthreads, static_cast<unsigned>(nseeds));

    std::vector<std::thread> pool;
    for (unsigned t = 0; t < nthreads; ++t) {
        pool.push_back(std::thread([&, t]() {
            for (int s = static_cast<int>(t); s < nseeds; s += static_cast<int>(nthreads)) {
                results[s] = eval_seed(0x5EEDull * 1000003ull + static_cast<uint64_t>(s), wp, table, ap);
            }
        }));
    }
    for (size_t i = 0; i < pool.size(); ++i) pool[i].join();

    Summary sm;
    sm.seeds = nseeds;
    std::vector<float> errs, lands;
    errs.reserve(nseeds);
    for (int s = 0; s < nseeds; ++s) {
        const SeedResult& r = results[s];
        if (r.missing_biomes > 0) ++sm.presence_failures;
        if (r.max_quota_err > 0.10f) ++sm.quota_failures;
        // The Spearman correlates each biome's danger_preferred against the
        // mean normalised AREA of the cells it got, so it measures whether
        // the assignment is radially ordered AND which way round. ADR-015
        // decision 1 reverses the field, so the correlation reverses with it:
        // the magnitude is the check and the sign is the configuration. An
        // unsigned test would pass either world and stop saying anything
        // about the one thing this check exists for.
        const float want = wp.danger_invert ? -r.spearman : r.spearman;
        if (want < 0.8f) ++sm.radial_failures;
        // v18: a 29.4% mean, seeds 25.5-33.3% over 200 (32% and 26% before).
        if (r.land_fraction < kLandSeedMin || r.land_fraction > 0.45f) ++sm.land_failures;
        if (r.adj_violations > 0) ++sm.adjacency_failures;
        if (!r.taper_ok) ++sm.taper_failures;
        // A DEGENERACY guard, not a connectivity requirement: the spawn
        // landmass has to hold enough land to start a game on. An archipelago
        // passes it by design, which is the point -- the design doc wants
        // island clusters (layer 3) and the old >= 75% foot-connectivity
        // assertion quietly forbade them. README section 8 has the history.
        // v18: a READING, not a check. With no centre floor a start can be a
        // bare islet (the layer 0 proposal: how lucky a start is is never
        // fenced). Counted and printed; find_spawn existing is still asserted
        // by the spawn check.
        if (r.home_cells < kHomeMinCells) ++sm.home_failures;
        if (!r.boat_all_biomes) ++sm.boat_failures;
        if (r.spawn_strict) ++sm.spawn_strict_n;
        if (r.spawn_relaxed_out) ++sm.spawn_relaxed_out_n;
        if (r.spawn_relax >= 0 && r.spawn_relax < 8) ++sm.spawn_relax_hist[r.spawn_relax];
        if (r.spawn_fail_worst >= 0 && r.spawn_fail_worst < 8) ++sm.spawn_bind[r.spawn_fail_worst];
        sm.mean_spawn_dist += r.spawn_dist;
        if (r.wall_gaps > 0 || r.wall_tier_breaks > 0) ++sm.wall_failures;
        if (r.face_lod > sm.face_lod_worst) sm.face_lod_worst = r.face_lod;
        sm.face_probes += r.face_probes;
        if (r.talus_rise > sm.talus_rise_max) sm.talus_rise_max = r.talus_rise;
        if (r.talus_grade > sm.talus_grade_max) sm.talus_grade_max = r.talus_grade;
        if (r.talus_lod > sm.talus_lod_worst) sm.talus_lod_worst = r.talus_lod;
        if (r.talus_bump > sm.talus_bump_max) sm.talus_bump_max = r.talus_bump;
        sm.talus_probes += r.talus_probes;
        sm.wall_gaps += r.wall_gaps;
        sm.wall_tier_breaks += r.wall_tier_breaks;
        sm.mean_r_wall += r.r_wall;
        sm.min_r_wall = std::min(sm.min_r_wall, r.r_wall);
        sm.max_r_wall = std::max(sm.max_r_wall, r.r_wall);
        sm.mean_wall_outside += r.wall_outside;
        sm.mean_wall_pocket += r.wall_pocket;
        sm.min_wall_pocket = std::min(sm.min_wall_pocket, r.wall_pocket);
        sm.max_wall_pocket = std::max(sm.max_wall_pocket, r.wall_pocket);
        sm.min_wall_rise = std::min(sm.min_wall_rise, r.wall_worst_rise);
        sm.min_wall_abs = std::min(sm.min_wall_abs, r.wall_worst_abs);
        sm.mean_centre_share += r.centre_share;
        sm.min_centre_share = std::min(sm.min_centre_share, r.centre_share);
        sm.wall_target = r.wall_target;
        if (r.spawn_cell < 0 || !r.spawn_coastal || !r.spawn_calmest) ++sm.spawn_failures;
        if (r.slope_gentle < 0.60f) ++sm.slope_failures;
        if (r.lod_worst > 1.0f) {
            ++sm.lod_failures;
            std::fprintf(stderr, "  LOD: seed index %d, %.2f voxels at (%.0f, %.0f), voxel %.1f m\n",
                         s, r.lod_worst, r.lod_x, r.lod_z, r.lod_voxel);
        }
        if (r.adj_violations > 0 && r.adj_a >= 0)
            std::fprintf(stderr, "  adjacency: seed index %d, %s next to %s (%d edges)\n",
                         s, table[r.adj_a].name.c_str(),
                         table[r.adj_b].name.c_str(), r.adj_violations);
        sm.max_lod_worst = std::max(sm.max_lod_worst, r.lod_worst);
        // 5 cm: a tenth of a LOD 0 voxel, and two orders of magnitude above
        // what the continuous blend measures (worst 7 mm, which is slope
        // leaking through the 2 mm arm on steep ground, not a step).
        if (r.seam_h > 0.05f || r.seam_t > 0.05f) {
            ++sm.seam_failures;
            std::fprintf(stderr, "  blend seam: seed index %d, %.3f m base, %.3f m 3D at (%.1f, %.1f, %.1f)\n",
                         s, r.seam_h, r.seam_t, r.seam_tx, r.seam_ty, r.seam_tz);
        }
        sm.max_seam_h = std::max(sm.max_seam_h, r.seam_h);
        sm.max_seam_t = std::max(sm.max_seam_t, r.seam_t);
        sm.seam_crossings += r.seam_crossings;
        if (r.cover_bare > 0) ++sm.cover_failures;
        sm.cover_dry += r.cover_dry;
        sm.cover_bare += r.cover_bare;
        if (r.cover_dry > 0)
            sm.max_cover_bare = std::max(sm.max_cover_bare,
                                         static_cast<float>(r.cover_bare) / r.cover_dry);
        sm.mean_cave_fraction += r.cave_fraction;
        sm.mean_overhang_cols += r.overhang_cols;
        // 8 is a degeneracy guard, not a target: the measured spread over
        // 200 seeds is 12 to 24, and the low end is seeds with little land
        // rather than a broken layer.
        // With caves off (every cave_density 0) the check inverts: a single
        // shaft would be a hole in the ground that leads nowhere.
        if (r.caves_built > 0 || !r.cave_cells.empty()) {
            if (r.entrance_mouth_sealed > 0 || r.entrance_pinched > 0 || r.caves_breached > 0)
                ++sm.entrance_failures;
            sm.caves_breached += r.caves_breached;
            if (r.caves_breached > 0)
                std::fprintf(stderr, "  cave breach: seed index %d at (%.0f, %.1f, %.0f), %.2f m of cover\n",
                             s, r.breach_x, r.breach_y, r.breach_z, r.breach_cover);
            if (sm.cave_cells.empty()) {
                sm.cave_cells.assign(r.cave_cells.size(), 0);
                sm.cave_filled.assign(r.cave_filled.size(), 0);
                sm.cave_count.assign(r.cave_filled.size(), 0);
            }
            for (size_t b = 0; b < r.cave_cells.size(); ++b) {
                sm.cave_cells[b] += r.cave_cells[b];
                sm.cave_filled[b] += r.cave_filled[b];
                sm.cave_count[b] += r.cave_count[b];
            }
            sm.caves_built += r.caves_built;
            sm.placed_caves = true;
        } else if (caves_enabled(table)) {
            if (r.entrance_trunks < 8 || r.entrance_mouth_sealed > 0 ||
                r.entrance_pinched > 0) ++sm.entrance_failures;
        } else if (r.entrance_trunks != 0 || r.entrance_segs != 0) {
            ++sm.entrance_failures;
        }
        sm.entrance_mouths_sealed += r.entrance_mouth_sealed;
        sm.entrance_segs_pinched += r.entrance_pinched;
        sm.min_entrance_trunks = std::min(sm.min_entrance_trunks, r.entrance_trunks);
        sm.mean_entrance_trunks += r.entrance_trunks;
        sm.mean_entrance_reach += r.entrance_reach;
        // v51: a seed with NO valley is a reading, not a failure. Rivers are
        // shelved (ADR-021 decision 7) and layer 5 is dry valleys, which only
        // form on a landmass big enough to drain; the more archipelagic v51
        // has 6 seeds in 200 with none. One that climbs or strands still fails.
        if (r.river_ascending > 0 ||
            r.river_paths_to_ocean != r.river_paths_total) ++sm.river_failures;
        if (r.river_segments == 0) ++sm.river_none;
        if (r.river_ascending > 0) ++sm.river_climb;
        if (r.river_paths_to_ocean != r.river_paths_total) ++sm.river_stranded;
        sm.mean_river_segments += r.river_segments;
        if (sm.tree_per_ha.empty()) {
            sm.tree_per_ha.assign(table.size(), 0.0);
            sm.tree_seeds.assign(table.size(), 0);
        }
        for (size_t b = 0; b < table.size() && b < r.tree_area.size(); ++b) {
            if (r.tree_area[b] <= 0.0) continue;
            const double per_ha = r.tree_count[b] / r.tree_area[b] * 10000.0;
            sm.tree_per_ha[b] += per_ha;
            ++sm.tree_seeds[b];
            // A degeneracy guard: a biome that is configured with trees and
            // sampled over a real area, growing none at all.
            if (table[b].tree_density > 0.0f && table[b].tree_cover > 0.0f &&
                r.tree_area[b] >= 20000.0 && r.tree_count[b] == 0.0) ++sm.tree_bare_seeds;
        }
        sm.mean_golden_trees += r.golden_trees;
        if (sm.rock_per_ha.size() < r.rock_area.size()) {
            sm.rock_per_ha.resize(r.rock_area.size());
            sm.rock_seeds.resize(r.rock_area.size());
            sm.rock_total.resize(r.rock_area.size());
        }
        for (size_t kind = 0; kind < r.rock_count.size(); ++kind) {
            if (sm.rock_total[kind].empty()) sm.rock_total[kind].assign(table.size(), 0.0);
            for (size_t b = 0; b < r.rock_count[kind].size() && b < sm.rock_total[kind].size(); ++b)
                sm.rock_total[kind][b] += r.rock_count[kind][b];
        }
        for (size_t kind = 0; kind < r.rock_area.size(); ++kind) {
            if (sm.rock_per_ha[kind].empty()) {
                sm.rock_per_ha[kind].assign(table.size(), 0.0);
                sm.rock_seeds[kind].assign(table.size(), 0);
            }
            for (size_t b = 0; b < table.size() && b < r.rock_area[kind].size(); ++b) {
                if (r.rock_area[kind][b] <= 0.0) continue;
                sm.rock_per_ha[kind][b] += r.rock_count[kind][b] / r.rock_area[kind][b] * 10000.0;
                ++sm.rock_seeds[kind][b];
            }
        }
        sm.mean_golden_rocks += r.golden_rocks;
        sm.rocks_unseated += r.rocks_unseated;
        if (sm.forage_per_km2.empty()) {
            sm.forage_per_km2.assign(table.size(), 0.0);
            sm.forage_seeds.assign(table.size(), 0);
        }
        for (size_t b = 0; b < table.size() && b < r.forage_area.size(); ++b) {
            if (r.forage_area[b] <= 0.0) continue;
            sm.forage_per_km2[b] += r.forage_count[b] / r.forage_area[b] * 1.0e6;
            ++sm.forage_seeds[b];
        }
        if (r.forage_patches > 0.0) sm.forage_plants_per_patch += r.forage_plants / r.forage_patches;
        sm.mean_golden_forage += r.golden_forage;
        sm.forage_unseated += r.forage_unseated;
        if (sm.flat_per_seed.size() < table.size()) sm.flat_per_seed.assign(table.size(), 0.0);
        for (size_t b = 0; b < r.flat_by_biome.size() && b < table.size(); ++b) sm.flat_per_seed[b] += r.flat_by_biome[b];
        sm.mean_flats += r.flat_count;
        if (sm.site_per_seed.size() < r.site_by_kind.size()) {
            sm.site_per_seed.assign(r.site_by_kind.size(), 0.0);
            sm.site_home_per_seed.assign(r.site_by_kind.size(), 0.0);
            sm.site_relaxed.assign(r.site_by_kind.size(), 0.0);
            sm.site_foot_near.assign(r.site_by_kind.size(), 0.0f);
            sm.site_foot_seeds.assign(r.site_by_kind.size(), 0);
            if (sm.site_short.size() < r.site_by_kind.size())
                sm.site_short.assign(r.site_by_kind.size(), 0);
        }
        for (size_t k = 0; k < r.site_by_kind.size(); ++k) {
            sm.site_per_seed[k] += r.site_by_kind[k];
            sm.site_home_per_seed[k] += r.site_on_home[k];
            if (r.site_relax[k] > 0) sm.site_relaxed[k] += 1.0;
            if (k < r.site_short_seed.size() && r.site_short_seed[k]) sm.site_short[k] += 1;
            if (r.site_nearest_foot[k] >= 0.0f) {
                sm.site_foot_near[k] += r.site_nearest_foot[k];
                ++sm.site_foot_seeds[k];
            }
        }
        sm.mean_sites += r.site_count;
        sm.site_overlaps += r.site_overlaps;
        if (sm.site_overlap_pair.empty()) sm.site_overlap_pair = r.site_overlap_pair;
        sm.site_spacing_fails += r.site_spacing_fails;
        sm.site_spread_fails += r.site_spread_fails;
        sm.site_river_fails += r.site_river_fails;
        sm.site_flat_fails += r.site_flat_fails;
        sm.site_wet_fails += r.site_wet_fails;
        sm.site_drowned_fails += r.site_drowned_fails;
        sm.site_ore_fails += r.site_ore_fails;
        sm.site_shrine_far += r.site_shrine_far;
        sm.site_shrine_none += r.site_shrine_none;
        sm.site_shrine_offshore += r.site_shrine_offshore;
        sm.site_lip_m = std::max(sm.site_lip_m, r.site_lip_m);
        sm.site_lip_n += r.site_lip_n;
        sm.site_lip_of += r.site_lip_of;
        sm.site_shrine_wild += r.site_shrine_wild;
        if (sm.site_anchor_ds.size() < r.site_anchor_d.size()) sm.site_anchor_ds.resize(r.site_anchor_d.size());
        for (size_t k = 0; k < r.site_anchor_d.size(); ++k)
            if (r.site_anchor_d[k] >= 0.0f) sm.site_anchor_ds[k].push_back(r.site_anchor_d[k]);
        if (r.site_shrine_m > sm.site_shrine_max) sm.site_shrine_max = r.site_shrine_m;
        sm.site_worst_pad = std::max(sm.site_worst_pad, r.site_worst_pad);
        sm.site_worst_3d = std::max(sm.site_worst_3d, r.site_worst_3d);
        sm.flat_mean_radius += r.flat_mean_radius;
        sm.flat_worst_pad = std::max(sm.flat_worst_pad, r.flat_worst_pad);
        sm.flat_worst_3d = std::max(sm.flat_worst_3d, r.flat_worst_3d);
        sm.flat_worst_rim = std::max(sm.flat_worst_rim, r.flat_worst_rim);
        sm.min_home_share = std::min(sm.min_home_share, r.home_share);
        sm.mean_raw_land += r.raw_land;
        sm.max_raw_land = std::max(sm.max_raw_land, r.raw_land);
        sm.mean_knee_land += r.knee_land;
        sm.max_knee_land = std::max(sm.max_knee_land, r.knee_land);
        sm.mean_knee_ms += r.knee_ms;
        sm.max_knee_ms = std::max(sm.max_knee_ms, r.knee_ms);
        sm.mean_reach += r.reach_share;
        if (r.mt_on) {
            ++sm.mt_seeds;
            bool bad = false;
            if (r.mt_candidates < table.mountains.outer_count) {
                ++sm.mt_short; bad = true;
                std::fprintf(stderr, "  mountains: seed index %d placed %d of %d boss candidates\n",
                             s, r.mt_candidates, table.mountains.outer_count);
            }
            if (r.mt_candidates > 0 && r.mt_cand_prom_min < table.mountains.outer_min_m) {
                ++sm.mt_low; bad = true;
                std::fprintf(stderr, "  mountains: seed index %d, a boss candidate stands %.0f m over its foot\n",
                             s, r.mt_cand_prom_min);
            }
            if (r.mt_lod > 1.0f) {
                ++sm.mt_lod_fail; bad = true;
                std::fprintf(stderr, "  mountains: seed index %d, LOD %.2f voxels on a massif\n", s, r.mt_lod);
            }
            if (bad) ++sm.mt_failures;
            ++sm.mt_near_hist[std::min(r.mt_near_spawn, 4)];
            if (r.mt_true >= 0 && r.mt_true < 4) ++sm.mt_true_idx[r.mt_true];
            if (r.mt_true_quad >= 0) ++sm.mt_true_quad[r.mt_true_quad];
            sm.mt_parents += r.mt_parents;
            sm.mt_count += r.mt_count;
            sm.mt_cliff += r.mt_cliff;
            sm.mt_share += r.mt_share;
            sm.mt_lod = std::max(sm.mt_lod, r.mt_lod);
            if (r.mt_candidates > 0) sm.mt_cand_min = std::min(sm.mt_cand_min, r.mt_cand_prom_min);
            sm.mt_prom_lo = std::min(sm.mt_prom_lo, r.mt_prom_min);
            sm.mt_prom_hi = std::max(sm.mt_prom_hi, r.mt_prom_max);
        }
        for (int k = 0; k < 5; ++k) {
            sm.ring_land[k] += r.ring_land[k];
            sm.ring_cells[k] += r.ring_cells[k];
            sm.ring_mass[k] += r.ring_mass[k];
        }
        sm.min_reach = std::min(sm.min_reach, r.reach_share);
        sm.max_reach = std::max(sm.max_reach, r.reach_share);
        sm.mean_shelf_km2 += r.shelf_km2;
        sm.max_shelf_km2 = std::max(sm.max_shelf_km2, r.shelf_km2);
        sm.reach_biome_hist[std::min(15, std::max(0, r.reach_biomes))] += 1;
        if (r.reach_biomes >= r.biomes_present) ++sm.reach_all_biomes;
        sm.min_rsize = std::min(sm.min_rsize, r.regime_size);
        sm.max_rsize = std::max(sm.max_rsize, r.regime_size);
        sm.min_rmean = std::min(sm.min_rmean, r.regime_mean);
        sm.max_rmean = std::max(sm.max_rmean, r.regime_mean);
        sm.min_ramp = std::min(sm.min_ramp, r.regime_amp);
        sm.max_ramp = std::max(sm.max_ramp, r.regime_amp);
        sm.mean_home_share += r.home_share;
        sm.mean_landmasses += r.landmasses;
        sm.max_landmasses = std::max(sm.max_landmasses, r.landmasses);
        sm.min_home_cells = std::min(sm.min_home_cells, r.home_cells);
        sm.min_slope_gentle = std::min(sm.min_slope_gentle, r.slope_gentle);
        sm.mean_cells += r.cells;
        sm.mean_land_cells += r.land_cells;
        sm.mean_land_frac += r.land_fraction;
        sm.mean_quota_err += r.max_quota_err;
        if (r.max_quota_err > sm.max_quota_err) {
            sm.worst_quota_biome = r.worst_quota_biome;
            sm.worst_quota_signed = r.worst_quota_signed;
        }
        sm.max_quota_err = std::max(sm.max_quota_err, r.max_quota_err);
        sm.start_land += r.start_land; sm.start_calm += r.start_calm; sm.start_far += r.start_far;
        if (r.start_far > 0.0) ++sm.start_far_seeds;
        sm.mean_spearman += r.spearman;
        sm.min_spearman = std::min(sm.min_spearman, r.spearman);
        sm.max_spearman = std::max(sm.max_spearman, r.spearman);
        sm.mean_patch_cells += r.mean_patch_cells;
        sm.mean_patch_km2 += r.mean_patch_km2;
        sm.mean_relaxed += r.relaxed;
        sm.mean_overflow += r.overflow;
        sm.mean_candidates += r.mean_candidates;
        errs.push_back(r.max_quota_err);
        lands.push_back(r.land_fraction);
    }
    const float inv = 1.0f / nseeds;
    sm.mean_cells *= inv; sm.mean_land_cells *= inv; sm.mean_land_frac *= inv;
    for (size_t i = 0; i < lands.size(); ++i) {
        sm.min_land_frac = std::min(sm.min_land_frac, lands[i]);
        sm.max_land_frac = std::max(sm.max_land_frac, lands[i]);
        const double d = lands[i] - sm.mean_land_frac;
        sm.sd_land_frac += static_cast<float>(d * d);
    }
    if (!lands.empty()) sm.sd_land_frac = std::sqrt(sm.sd_land_frac / lands.size());
    sm.mean_quota_err *= inv; sm.mean_spearman *= inv;
    sm.mean_spawn_dist *= inv;
    sm.mean_r_wall *= inv; sm.mean_wall_outside *= inv; sm.mean_wall_pocket *= inv;
    sm.mean_centre_share *= inv;
    sm.mean_patch_cells *= inv; sm.mean_patch_km2 *= inv;
    sm.mean_relaxed *= inv; sm.mean_overflow *= inv; sm.mean_candidates *= inv;
    sm.mean_river_segments *= inv;
    sm.mean_golden_trees *= inv;
    sm.mean_golden_rocks *= inv;
    sm.mean_golden_forage *= inv;
    sm.forage_plants_per_patch *= inv;
    // Flat sites: every pad level to 2 cm through terrain_height, every
    // shoulder walkable (rise over run under 0.6, ~31 degrees), every biome
    // configured with sites gets some, and none configured without gets more
    // than a trace from a neighbour's blend.
    sm.mean_flats *= inv;
    sm.flat_mean_radius = static_cast<float>(sm.flat_mean_radius * inv);
    for (size_t b = 0; b < sm.flat_per_seed.size(); ++b) sm.flat_per_seed[b] *= inv;
    // Layer 11: decision 6's own acceptance list, plus the three readings
    // that are deliberately NOT assertions (count on the spawn landmass, the
    // nearest on foot, and the 3D relief over a pad).
    if (table.sites.present) {
        int fails = 0;
        sm.mean_sites *= inv;
        for (size_t k = 0; k < sm.site_per_seed.size(); ++k) {
            const worldgen::SiteKind& kd = table.sites.kinds[k];
            sm.site_per_seed[k] *= inv;
            sm.site_home_per_seed[k] *= inv;
            if (sm.site_foot_seeds[k] > 0) sm.site_foot_near[k] /= sm.site_foot_seeds[k];
            // Every kind meets its count on every seed. A per_km2 kind has
            // no count to meet, so what is asserted of it is that it grows
            // at all -- a density that came out zero is a kind nobody would
            // ever see and is the same fault one level down.
            if (kd.per_km2 > 0.0f) {
                if (sm.site_per_seed[k] <= 0.0) ++fails;
            } else if (sm.site_short[k] > 0) {
                ++fails;
            }
        }
        if (sm.site_overlaps > 0) ++fails;
        if (sm.site_spread_fails > 0) ++fails;
        if (sm.site_flat_fails > 0) ++fails;
        if (sm.site_wet_fails > 0) ++fails;
        if (sm.site_drowned_fails > 0) ++fails;
        if (sm.site_ore_fails > 0) ++fails;
        if (sm.site_shrine_none > 0) ++fails;
        if (sm.site_shrine_wild > 0) ++fails;
        // The same 2 cm layer 5b's pads are held to.
        if (sm.site_worst_pad > 0.02f) ++fails;
        sm.site_failures = fails;
    }
    if (table.flats.present) {
        int fails = 0;
        if (sm.flat_worst_pad > 0.02f) ++fails;
        if (sm.flat_worst_rim > 0.6f) ++fails;
        double most = 0.0;
        for (size_t b = 0; b < sm.flat_per_seed.size(); ++b) most = std::max(most, sm.flat_per_seed[b]);
        for (size_t b = 0; b < sm.flat_per_seed.size(); ++b) {
            if (table[b].flat_chance > 0.0f && sm.flat_per_seed[b] <= 0.0) ++fails;
            if (table[b].flat_chance <= 0.0f && sm.flat_per_seed[b] > 0.05 * most) ++fails;
        }
        sm.flat_failures = fails;
    }
    // How far over the trace bar a reading must sit, in its own standard errors,
// before it is a leak rather than a short run.
static const double kRockTraceSigma = 2.0;

// Rocks: every biome configured with a KIND grows some of it (mean over
    // the seeds it appeared in), none configured without grows more than a
    // trace from a neighbour's blend, and every pinned rock is seated. The
    // rule is the two classes' own, widened to the list -- each kind judged
    // against its OWN busiest biome, since an ore node is a hundredth of a
    // boulder's density and one shared maximum would excuse every trace.
    if (table.rocks.present) {
        int fails = 0;
        for (size_t kind = 0; kind < sm.rock_per_ha.size(); ++kind) {
            double max_ha = 0.0;
            for (size_t b = 0; b < sm.rock_per_ha[kind].size(); ++b) {
                if (sm.rock_seeds[kind][b] > 0) sm.rock_per_ha[kind][b] /= sm.rock_seeds[kind][b];
                if (sm.rock_per_ha[kind][b] > max_ha) max_ha = sm.rock_per_ha[kind][b];
            }
            // THE TRACE HALF IS AN ESTIMATE AND IS JUDGED AS ONE. A kind's
            // leak into a biome that does not grow it is a COUNT, so its
            // standard error is 1 / sqrt(count) of itself; an ore node is a
            // hundredth of a boulder's density, so on a short run that leak
            // is a handful of instances and the 5% comparison reads noise.
            // Measured: this check failed at 8 seeds and passed at 200 with
            // nothing between them but seeds, and the one it called a leak
            // (garnet in highland) is 3.1% of badlands' at 200 against 6.9%
            // at 8. So a trace fails only when it clears the bar by more
            // than kRockTraceSigma standard errors -- which has no power on
            // a short run, correctly, rather than an answer. The
            // grows-where-configured half needs one instance and still runs.
            // v30: A RING-BOUND KIND IS NOT CONFIGURED BY BIOME AT ALL. Its
            // density is the ROW's and where it grows is decided by where the
            // ring runs, so every biome the ring crosses grows it and none of
            // them "configures" it -- the trace rule would call all of them
            // leaks. The thing worth asserting about it is that it grows,
            // which it must do on the apron of a ring every seed has.
            if (kind < table.rocks.kinds.size() && table.rocks.kinds[kind].on_wall) {
                if (table.wall.present && max_ha <= 0.0) ++fails;
                continue;
            }
            // v31: NOR IS ONE BOUND TO AN ANCHORED SITE. The oracle tablet
            // stands where the SPAWN is, so which biome grows its stone is
            // the spawn's business: tablet_stone is configured for both
            // tier-1 biomes so a tablet in either can be seen, and over 200
            // seeds every tablet stood in meadows -- which read as forest
            // "configured and never grown". Assert that it grows. This
            // exempts shrine_stone too (the satyr shrine is anchored), which
            // was passing the stricter rule and now only has to grow.
            if (kind < table.rocks.kinds.size() && table.rocks.kinds[kind].site >= 0 &&
                size_t(table.rocks.kinds[kind].site) < table.sites.kinds.size() &&
                table.sites.kinds[size_t(table.rocks.kinds[kind].site)].anchor_spawn) {
                if (max_ha <= 0.0) ++fails;
                continue;
            }
            for (size_t b = 0; b < sm.rock_per_ha[kind].size(); ++b) {
                if (sm.rock_seeds[kind][b] == 0) continue;
                const float d = kind < table[b].rock_density.size()
                                ? table[b].rock_density[kind] : 0.0f;
                const double cfg = d * table[b].rock_cover;
                if (cfg > 0.0 && sm.rock_per_ha[kind][b] <= 0.0) {
                    ++fails;
                    std::fprintf(stderr, "  rocks: %s configured in %s and never grown\n",
                                 table.rocks.kinds[kind].name.c_str(), table[b].name.c_str());
                }
                if (cfg > 0.0 || sm.rock_per_ha[kind][b] <= 0.05 * max_ha) continue;
                const double seen = kind < sm.rock_total.size() && b < sm.rock_total[kind].size()
                                    ? sm.rock_total[kind][b] : 0.0;
                const double se = seen > 0.0 ? sm.rock_per_ha[kind][b] / std::sqrt(seen) : 1e30;
                if (sm.rock_per_ha[kind][b] - 0.05 * max_ha > kRockTraceSigma * se) {
                    ++fails;
                    std::fprintf(stderr, "  rocks: %s leaks into %s at %.3g/ha against %.3g in its busiest\n",
                                 table.rocks.kinds[kind].name.c_str(), table[b].name.c_str(),
                                 sm.rock_per_ha[kind][b], max_ha);
                }
                else ++sm.rock_thin;
            }
        }
        if (sm.rocks_unseated > 0) ++fails;
        sm.rock_failures = fails;
    }
    // Forage: every biome configured with a species grows patches of it (all
    // species summed, mean over the seeds it appeared in), none configured
    // without grows more than a trace from a neighbour's blend, and every
    // pinned plant is seated on the real surface.
    if (table.forage.present) {
        int fails = 0;
        double most = 0.0;
        for (size_t b = 0; b < sm.forage_per_km2.size(); ++b) {
            if (sm.forage_seeds[b] > 0) sm.forage_per_km2[b] /= sm.forage_seeds[b];
            if (sm.forage_per_km2[b] > most) most = sm.forage_per_km2[b];
        }
        for (size_t b = 0; b < sm.forage_per_km2.size(); ++b) {
            if (sm.forage_seeds[b] == 0) continue;
            float cfg = 0.0f;
            for (size_t k = 0; k < table[b].forage.size(); ++k) cfg += table[b].forage[k];
            if (cfg > 0.0f && sm.forage_per_km2[b] <= 0.0) ++fails;
            if (cfg <= 0.0f && sm.forage_per_km2[b] > 0.05 * most) ++fails;
        }
        if (sm.forage_unseated > 0) ++fails;
        sm.forage_failures = fails;
    }
    // Trees: what each biome actually grew, against what it was configured to
    // grow (density x cover, the expected share of candidate cells). The
    // configured ranking must survive into the world: altitude, slope, shore
    // and river exclusions thin every biome differently, and a biome whose
    // ground is mostly too steep would invert the order the table asks for.
    {
        double max_ha = 0.0;
        for (size_t b = 0; b < sm.tree_per_ha.size(); ++b) {
            if (sm.tree_seeds[b] > 0) sm.tree_per_ha[b] /= sm.tree_seeds[b];
            if (sm.tree_per_ha[b] > max_ha) max_ha = sm.tree_per_ha[b];
        }
        int fails = 0;
        std::vector<double> want, have;
        for (size_t b = 0; b < sm.tree_per_ha.size(); ++b) {
            const double cfg = table[b].tree_density * table[b].tree_cover;
            if (cfg > 0.0 && sm.tree_per_ha[b] <= 0.0) ++fails;           // treed, grew none
            if (cfg <= 0.0 && sm.tree_per_ha[b] > 0.05 * max_ha) ++fails; // bare, but wooded
            want.push_back(cfg);
            have.push_back(sm.tree_per_ha[b]);
        }
        // Spearman by ranks, ties averaged.
        auto ranks = [](const std::vector<double>& v) {
            std::vector<size_t> o(v.size());
            for (size_t i = 0; i < o.size(); ++i) o[i] = i;
            std::sort(o.begin(), o.end(), [&](size_t a, size_t b) { return v[a] < v[b]; });
            std::vector<double> r(v.size(), 0.0);
            for (size_t i = 0; i < o.size();) {
                size_t j = i;
                while (j + 1 < o.size() && v[o[j + 1]] == v[o[i]]) ++j;
                for (size_t k = i; k <= j; ++k) r[o[k]] = 0.5 * (double(i) + double(j));
                i = j + 1;
            }
            return r;
        };
        if (want.size() >= 3) {
            const std::vector<double> ra = ranks(want), rb = ranks(have);
            double ma = 0, mb = 0;
            for (size_t i = 0; i < ra.size(); ++i) { ma += ra[i]; mb += rb[i]; }
            ma /= ra.size(); mb /= rb.size();
            double sab = 0, saa = 0, sbb = 0;
            for (size_t i = 0; i < ra.size(); ++i) {
                sab += (ra[i] - ma) * (rb[i] - mb);
                saa += (ra[i] - ma) * (ra[i] - ma);
                sbb += (rb[i] - mb) * (rb[i] - mb);
            }
            sm.tree_spearman = (saa > 0 && sbb > 0) ? float(sab / std::sqrt(saa * sbb)) : 0.0f;
        }
        if (sm.tree_spearman < 0.80f) ++fails;
        // At most 2% of seeds may have a treed biome that grew nothing: a
        // biome sampled at one or two cells high on a mountain can be bare
        // for real.
        if (sm.tree_bare_seeds > nseeds / 50) ++fails;
        sm.tree_failures = fails;
    }
    sm.mean_entrance_trunks *= inv; sm.mean_entrance_reach *= inv;
    // Placed caves' guarantee: at least 90% of the cells whose centre stands
    // on a biome's dry land hold a cave, for every biome that has caves.
    if (sm.placed_caves) {
        for (size_t b = 0; b < sm.cave_cells.size(); ++b) {
            if (table[b].cave_per_km2 <= 0.0f) continue;
            // Caves of the biome per km2 of its dry land. The land is the
            // candidate cells (centre on its dry land) times a cell's area,
            // 1 / per_km2 km2 each, so the density is count / cells x
            // per_km2. Every cave counts, edge cells included: a cell whose
            // centre is sea can still hold its biome's cave.
            if (sm.cave_cells[b] == 0 || sm.cave_count[b] < 0.9 * sm.cave_cells[b]) ++sm.entrance_failures;
        }
    }
    sm.mean_cave_fraction *= inv; sm.mean_overhang_cols *= inv;
    sm.mean_home_share *= inv; sm.mean_landmasses *= inv;
    sm.mean_raw_land *= inv; sm.mean_knee_land *= inv; sm.mean_knee_ms *= inv;
    sm.mean_reach *= inv; sm.mean_shelf_km2 *= inv;
    std::sort(errs.begin(), errs.end());
    sm.p95_quota_err = errs[std::min<size_t>(errs.size() - 1, static_cast<size_t>(errs.size() * 0.95))];
    return sm;
}

static void print_summary(const char* label, const Summary& s) {
    std::printf("%-24s %5.0f %5.0f %5.1f%%  %5.1f%% %5.1f%% %5.1f%%  %5.2f %5.2f  %4.1f %5.2f  %4.1f %4.1f  %3d %3d %3d %3d %3d\n",
                label, s.mean_cells, s.mean_land_cells, 100.0 * s.mean_land_frac,
                100.0 * s.mean_quota_err, 100.0 * s.p95_quota_err, 100.0 * s.max_quota_err,
                s.mean_spearman, s.min_spearman,
                s.mean_patch_cells, s.mean_patch_km2,
                s.mean_relaxed, s.mean_candidates,
                s.presence_failures, s.quota_failures, s.radial_failures, s.land_failures,
                s.adjacency_failures);
}

static void print_header() {
    std::printf("\n%-24s %5s %5s %6s  %-21s %-12s %-11s %-10s %s\n",
                "config", "cells", "land", "land%", "quota err mean/p95/max",
                "spearman", "patch c/km2", "relax/cand", "fail: pres quota rad land adj");
    std::printf("%s\n", std::string(136, '-').c_str());
}

static void print_detail(const WorldParams& wp, const ArchetypeTable& table,
                         const AssignParams& ap, uint64_t seed) {
    const SeedResult r = eval_seed(seed, wp, table, ap);
    std::printf("\nper-biome, one seed (R=%.0fkm, contiguity=%.2f): %d cells, %d land, land %.1f%%\n",
                wp.radius / 1000.0f, ap.contiguity_bonus, r.cells, r.land_cells, 100.0f * r.land_fraction);
    std::printf("%-12s %6s %8s %8s %9s\n", "biome", "cells", "target", "actual", "rel err");
    std::printf("%s\n", std::string(48, '-').c_str());
    for (size_t b = 0; b < table.size(); ++b) {
        const float target = table[b].area_fraction;
        const float actual = r.biome_share[b];
        std::printf("%-12s %6d %7.1f%% %7.1f%% %8.1f%%\n",
                    table[b].name.c_str(), r.biome_cells[b],
                    100.0f * target, 100.0f * actual, 100.0f * (actual - target) / target);
    }
    std::printf("relaxed %d, overflow %d\n", r.relaxed, r.overflow);
}

// --- dependency-free image output ------------------------------------------
// 24-bit uncompressed BMP. Chosen over PNG because a PNG writer needs zlib
// framing and CRCs, which is more code than a debug image is worth, and the
// harness is meant to stay dependency-free. Convert in CI if an artifact
// viewer insists on PNG.
static bool write_bmp(const char* path, int w, int h, const std::vector<unsigned char>& rgb) {
    const int      row_raw = w * 3;
    const int      pad     = (4 - (row_raw % 4)) % 4;
    const int      row     = row_raw + pad;
    const uint32_t bytes   = static_cast<uint32_t>(row) * static_cast<uint32_t>(h);
    const uint32_t offset  = 14 + 40;

    std::FILE* f = std::fopen(path, "wb");
    if (!f) return false;

    unsigned char hdr[14 + 40];
    std::memset(hdr, 0, sizeof(hdr));
    hdr[0] = 'B'; hdr[1] = 'M';
    const auto put32 = [](unsigned char* p, uint32_t v) {
        p[0] = v & 255u; p[1] = (v >> 8) & 255u; p[2] = (v >> 16) & 255u; p[3] = (v >> 24) & 255u;
    };
    const auto put16 = [](unsigned char* p, uint16_t v) { p[0] = v & 255u; p[1] = (v >> 8) & 255u; };
    put32(hdr +  2, offset + bytes);
    put32(hdr + 10, offset);
    put32(hdr + 14, 40);
    put32(hdr + 18, static_cast<uint32_t>(w));
    put32(hdr + 22, static_cast<uint32_t>(h));   // positive height = bottom-up
    put16(hdr + 26, 1);
    put16(hdr + 28, 24);
    put32(hdr + 34, bytes);
    put32(hdr + 38, 2835);
    put32(hdr + 42, 2835);
    std::fwrite(hdr, 1, sizeof(hdr), f);

    std::vector<unsigned char> line(static_cast<size_t>(row), 0);
    for (int y = h - 1; y >= 0; --y) {           // BMP rows run bottom-up
        for (int x = 0; x < w; ++x) {
            const size_t s = (static_cast<size_t>(y) * w + x) * 3;
            line[x * 3 + 0] = rgb[s + 2];        // B
            line[x * 3 + 1] = rgb[s + 1];        // G
            line[x * 3 + 2] = rgb[s + 0];        // R
        }
        std::fwrite(line.data(), 1, static_cast<size_t>(row), f);
    }
    std::fclose(f);
    return true;
}

// Debug palette. Deliberately here rather than in archetypes.json: the design
// doc puts presentation explicitly outside the archetype contract, and the
// generator must not grow a dependency on what a biome looks like.
static bool contact_sheet(const WorldParams& wp, const ArchetypeTable& table,
                          const AssignParams& ap, const char* path, int tile,
                          bool relief = false) {
    const int cols = 8, rows = 8, gap = 2;
    const int W = cols * tile + (cols + 1) * gap;
    const int H = rows * tile + (rows + 1) * gap;
    std::vector<unsigned char> img(static_cast<size_t>(W) * H * 3, 26);

    unsigned nthreads = std::thread::hardware_concurrency();
    if (nthreads == 0) nthreads = 4;
    nthreads = std::min<unsigned>(nthreads, 64u);

    std::vector<std::thread> pool;
    for (unsigned t = 0; t < nthreads; ++t) {
        pool.push_back(std::thread([&, t]() {
            for (int s = static_cast<int>(t); s < 64; s += static_cast<int>(nthreads)) {
                const SeedWorld w = build_world(0x5EEDull * 1000003ull + static_cast<uint64_t>(s),
                                                wp, table, ap);
                const int ox = gap + (s % cols) * (tile + gap);
                const int oy = gap + (s / cols) * (tile + gap);
                if (relief) render_relief_tile(w, wp, table, img, W, ox, oy, tile);
                else        render_tile(w, wp, img, W, ox, oy, tile);
            }
        }));
    }
    for (size_t i = 0; i < pool.size(); ++i) pool[i].join();

    return write_bmp(path, W, H, img);
}

// One seed, rendered large. Rivers are 40-170 m wide and a contact-sheet tile
// is ~87 m per pixel, so the drainage is sub-pixel there and can only be judged
// close up.
static bool single_relief(const WorldParams& wp, const ArchetypeTable& table,
                          const AssignParams& ap, uint64_t seed,
                          const char* path, int tile) {
    std::vector<unsigned char> img(static_cast<size_t>(tile) * tile * 3, 26);
    const SeedWorld w = build_world(seed, wp, table, ap);
    render_relief_tile(w, wp, table, img, tile, 0, 0, tile);
    return write_bmp(path, tile, tile, img);
}


// --- land fraction as a distribution ------------------------------------------
// Solve one GLOBAL offset for a target mean, then report what the seeds
// actually do around it. The spread is the product, not an error bar: the
// worlds that break into archipelagos are this distribution's low tail.
static void land_report_header() {
    std::printf("\n%-8s %-9s %-25s %-13s %-15s %-8s %s\n",
                "target", "offset", "land% mean/min/max/sd", "landmasses",
                "spawn mean/worst", "quotamx", "fails: quota pres boat");
    std::printf("%s\n", std::string(104, '-').c_str());
}

static void land_report_row(float target, int nseeds, const WorldParams& base,
                            const ArchetypeTable& table, const AssignParams& ap) {
    // The solve is cheap because it only needs layer 0, so it can afford more
    // seeds than the full run below.
    const float off = solve_land_offset(base, target, 24, 256);
    WorldParams wp = base;
    wp.land_offset = off;

    const Summary s = run(nseeds, wp, table, ap);
    std::printf("%6.1f%%  %+8.4f  %5.1f %5.1f %5.1f %5.2f  %4.1f(max%2d)  %5.1f%%/%5.1f%%  %5.1f%%   %3d %3d %3d%s\n",
                100.0 * target, off,
                100.0 * s.mean_land_frac, 100.0 * s.min_land_frac,
                100.0 * s.max_land_frac, 100.0 * s.sd_land_frac,
                s.mean_landmasses, s.max_landmasses,
                100.0 * s.mean_home_share, 100.0 * s.min_home_share,
                100.0 * s.max_quota_err,
                s.quota_failures, s.presence_failures, s.boat_failures,
                (s.quota_failures || s.presence_failures || s.boat_failures)
                    ? "  <-- fails" : "");
    // ADR-021 phase 2: by ring, the land share and the landmass a land cell is on.
    std::printf("         rings land");
    for (int k = 0; k < 5; ++k) std::printf(" %4.1f%%", s.ring_cells[k] > 0 ? 100.0 * s.ring_land[k] / s.ring_cells[k] : 0.0);
    std::printf("   mass");
    for (int k = 0; k < 5; ++k) std::printf(" %4.1f%%", s.ring_land[k] > 0 ? 100.0 * s.ring_mass[k] / s.ring_land[k] : 0.0);
    std::printf("   on foot %.1f%%\n", 100.0 * s.mean_reach);
}

// --- adjacency test --------------------------------------------------------
// The constraints in archetypes.json are currently honoured only by accident:
// the candidate set is ~1, so the cost function never gets to apply the
// penalty. This picks the two biomes whose danger bands overlap most, forbids
// them from bordering, and counts how often that rule is broken.
static void test_adjacency(int nseeds, const WorldParams& wp, const ArchetypeTable& base,
                           const AssignParams& ap, float band_scale, bool header) {
    ArchetypeTable table = base;
    for (size_t b = 0; b < table.biomes.size(); ++b) {
        BiomeArchetype& a = table.biomes[b];
        const float lo = a.danger_preferred - (a.danger_preferred - a.danger_band_min) * band_scale;
        const float hi = a.danger_preferred + (a.danger_band_max - a.danger_preferred) * band_scale;
        a.danger_band_min = std::max(0.0f, lo);
        a.danger_band_max = std::min(1.0f, hi);
    }

    int   pi = -1, pj = -1;
    float best_overlap = -1.0f;
    for (size_t i = 0; i < table.size(); ++i) {
        for (size_t j = i + 1; j < table.size(); ++j) {
            const float ov = std::min(table[i].danger_band_max, table[j].danger_band_max) -
                             std::max(table[i].danger_band_min, table[j].danger_band_min);
            if (ov > best_overlap) { best_overlap = ov; pi = static_cast<int>(i); pj = static_cast<int>(j); }
        }
    }
    table.biomes[pi].adjacency_mask |= (1u << pj);
    table.biomes[pj].adjacency_mask |= (1u << pi);

    std::vector<int> viol(nseeds, 0), borders(nseeds, 0);
    unsigned nthreads = std::thread::hardware_concurrency();
    if (nthreads == 0) nthreads = 4;
    nthreads = std::min<unsigned>(nthreads, static_cast<unsigned>(nseeds));

    std::vector<std::thread> pool;
    for (unsigned t = 0; t < nthreads; ++t) {
        pool.push_back(std::thread([&, t]() {
            for (int s = static_cast<int>(t); s < nseeds; s += static_cast<int>(nthreads)) {
                const SeedWorld w = build_world(0x5EEDull * 1000003ull + static_cast<uint64_t>(s),
                                                wp, table, ap);
                const int n = static_cast<int>(w.cells.size());
                for (int i = 0; i < n; ++i) {
                    if (w.biome[i] < 0) continue;
                    for (int k = w.graph.offset[i]; k < w.graph.offset[i + 1]; ++k) {
                        const int j = w.graph.list[k];
                        if (j <= i || w.biome[j] < 0) continue;
                        ++borders[s];
                        if ((table[w.biome[i]].adjacency_mask >> w.biome[j]) & 1u) ++viol[s];
                    }
                }
            }
        }));
    }
    for (size_t i = 0; i < pool.size(); ++i) pool[i].join();

    long long total_v = 0, total_b = 0;
    int seeds_with = 0;
    for (int s = 0; s < nseeds; ++s) {
        total_v += viol[s];
        total_b += borders[s];
        if (viol[s] > 0) ++seeds_with;
    }

    if (header) {
        std::printf("\nforbidding %s <-> %s (band overlap %.2f), %d seeds\n",
                    table[pi].name.c_str(), table[pj].name.c_str(), best_overlap, nseeds);
        std::printf("%-12s %10s %10s %12s %8s\n",
                    "bands", "borders", "violations", "seeds w/ any", "verdict");
        std::printf("%s\n", std::string(56, '-').c_str());
    }
    std::printf("x%-11.1f %10lld %10lld %9d/%-3d %8s\n",
                band_scale, total_b, total_v, seeds_with, nseeds,
                total_v == 0 ? "PASS" : "FAIL");
}

// --- golden seeds ----------------------------------------------------------
// Pinned hashes of the generator's output. Any change to the field function,
// the archetype table or layer 3 moves them -- deliberately. The gate is then
// "revert, or bump generator_version", which is the only way that discipline
// survives a year of tuning.
struct Golden {
    int generator_version = 0;
    std::vector<std::pair<uint64_t, uint64_t> > seeds;   // world seed -> hash
};

static const char* kGoldenPath = "worldgen/golden/golden.json";

// The eight seeds, hashed at a canonical resolution. The cell areas and the
// land mask are derived from the raster, so hashing at whatever --grid a run
// happened to use would pin a HARNESS setting rather than the generator, and
// the gate would fire on nothing.
static WorldParams golden_params(const WorldParams& wp) {
    WorldParams gw = wp;
    gw.grid = 1024;
    return gw;
}

static const int kGoldenSeeds = 8;

// One thread per seed. The gate sits on every build that touches worldgen/,
// and a check people are tempted to switch off is not a gate -- 4.2 s serial
// against 1.1 s here. Threading cannot move a hash: each seed is an
// independent build_world with its own per-feature seeds (invariant 4), and
// if that were ever untrue this is the one check that would say so.
// Per-layer hashes and seed 0's first trees, from the last golden_hashes.
static uint64_t g_layer_hash[kGoldenSeeds][6];
static std::string g_seed0_trees;
static uint64_t g_river_hash[kGoldenSeeds];
static int g_river_count[kGoldenSeeds];

static void golden_hashes(const WorldParams& wp, const ArchetypeTable& table,
                          const AssignParams& ap,
                          std::vector<std::pair<uint64_t, uint64_t> >& out) {
    const WorldParams gw = golden_params(wp);
    std::vector<uint64_t> hashes(kGoldenSeeds, 0);

    unsigned nthreads = std::thread::hardware_concurrency();
    if (nthreads == 0) nthreads = 4;
    nthreads = std::min<unsigned>(nthreads, static_cast<unsigned>(kGoldenSeeds));

    std::vector<std::thread> pool;
    for (unsigned th = 0; th < nthreads; ++th) {
        pool.push_back(std::thread([&, th]() {
            for (int i = static_cast<int>(th); i < kGoldenSeeds;
                 i += static_cast<int>(nthreads)) {
                const SeedResult r = eval_seed(static_cast<uint64_t>(i), gw, table, ap);
                hashes[i] = r.hash;
                for (int k = 0; k < 6; ++k) g_layer_hash[i][k] = r.layer_hash[k];
                g_river_hash[i] = r.river_hash;
                g_river_count[i] = r.river_count;
                if (i == 0) g_seed0_trees = r.tree_dump + "    seed 0's tiles:\n" + r.tile_dump;
            }
        }));
    }
    for (size_t i = 0; i < pool.size(); ++i) pool[i].join();

    out.clear();
    for (int i = 0; i < kGoldenSeeds; ++i) {
        out.push_back(std::make_pair(static_cast<uint64_t>(i), hashes[i]));
    }
}

// How many of the pinned hashes `now` disagrees with. A different COUNT of
// seeds is a move too: it means the pinned set is not the set being checked.
static int golden_moved_count(const Golden& g,
                              const std::vector<std::pair<uint64_t, uint64_t> >& now) {
    if (g.seeds.size() != now.size()) return static_cast<int>(now.size());
    int moved = 0;
    for (size_t i = 0; i < g.seeds.size(); ++i) {
        if (g.seeds[i].first != now[i].first || g.seeds[i].second != now[i].second) ++moved;
    }
    return moved;
}

static bool load_golden(Golden& g) {
    try {
        const jsonlite::Value root = jsonlite::parse_file(kGoldenPath);
        g.generator_version = static_cast<int>(root.number("generator_version"));
        const jsonlite::Array& list = root.array("seeds");
        for (size_t i = 0; i < list.size(); ++i) {
            const uint64_t s = static_cast<uint64_t>(list[i].number("seed"));
            const uint64_t h = std::strtoull(list[i].string("hash").c_str() + 2, nullptr, 16);
            g.seeds.push_back(std::make_pair(s, h));
        }
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

static bool write_golden(const Golden& g) {
    std::FILE* f = std::fopen(kGoldenPath, "wb");
    if (!f) return false;
    std::fprintf(f, "{\n  \"generator_version\": %d,\n", g.generator_version);
    std::fprintf(f, "  \"_note\": \"Pinned by tools/validate --bless. A diff here is a world "
                    "change: revert it, or bump generator_version. Hashes come from the C++ "
                    "build with contraction disabled, which ADR-001 makes the determinism "
                    "authority -- a GPU cannot produce a stable hash.\",\n");
    std::fprintf(f, "  \"seeds\": [\n");
    for (size_t i = 0; i < g.seeds.size(); ++i) {
        std::fprintf(f, "    { \"seed\": %llu, \"hash\": \"0x%016llx\" }%s\n",
                     static_cast<unsigned long long>(g.seeds[i].first),
                     static_cast<unsigned long long>(g.seeds[i].second),
                     i + 1 < g.seeds.size() ? "," : "");
    }
    std::fprintf(f, "  ]\n}\n");
    std::fclose(f);
    return true;
}


// --- the gate --------------------------------------------------------------
//
// M2: this is what the BUILD runs, not what someone remembers to run. Three
// states, and only the first is a pass:
//
//   version matches the pin, hashes match  -> the world is what it claims
//   version matches the pin, hashes moved  -> a silent world change
//   version differs from the pin           -> the pin is stale, bless it
//
// The second is the one the milestone is about. It cannot be cleared by
// re-pinning, because --bless refuses while kGeneratorVersion is unchanged:
// the only way out is to revert the change or say, in worldgen's own header,
// that the world is allowed to be different.
static int run_golden_gate(const WorldParams& wp, const ArchetypeTable& table,
                           const AssignParams& ap) {
    Golden g;
    const bool had = load_golden(g);
    std::vector<std::pair<uint64_t, uint64_t> > now;
    golden_hashes(wp, table, ap, now);

    if (!had) {
        std::printf("golden gate: no %s.\n", kGoldenPath);
        std::printf("  This world has never been pinned. Run:  validate --bless\n");
        return 1;
    }

    const int moved = golden_moved_count(g, now);

    if (g.generator_version != kGeneratorVersion) {
        std::printf("golden gate: worldgen/generator_version.h says %d, but %s\n",
                    kGeneratorVersion, kGoldenPath);
        std::printf("  holds hashes pinned at %d.\n", g.generator_version);
        std::printf("  %d of %d seeds %s.\n", moved, static_cast<int>(now.size()),
                    moved ? "differ" : "still agree");
        std::printf("  Re-pin the new version:  validate --bless\n");
        return 1;
    }

    if (moved > 0) {
        std::printf("golden gate: THE WORLD MOVED at generator_version %d.\n",
                    kGeneratorVersion);
        std::printf("  %d of %d golden seeds hash differently than %s pins.\n",
                    moved, static_cast<int>(now.size()), kGoldenPath);
        for (size_t i = 0; i < now.size() && i < g.seeds.size(); ++i) {
            if (g.seeds[i].second == now[i].second) continue;
            std::printf("    seed %llu: pinned 0x%016llx, now 0x%016llx\n",
                        static_cast<unsigned long long>(now[i].first),
                        static_cast<unsigned long long>(g.seeds[i].second),
                        static_cast<unsigned long long>(now[i].second));
        }
        std::printf("\n  By layer (grid / biomes / entrances / trees / rocks / forage), to compare with\n"
                    "  a build that agrees with the pin -- the layer that differs is\n"
                    "  the one that moved:\n");
        for (size_t i = 0; i < now.size(); ++i) {
            std::printf("    seed %llu: %016llx %016llx %016llx %016llx %016llx %016llx\n",
                        static_cast<unsigned long long>(now[i].first),
                        static_cast<unsigned long long>(g_layer_hash[i][0]),
                        static_cast<unsigned long long>(g_layer_hash[i][1]),
                        static_cast<unsigned long long>(g_layer_hash[i][2]),
                        static_cast<unsigned long long>(g_layer_hash[i][3]),
                        static_cast<unsigned long long>(g_layer_hash[i][4]),
                        static_cast<unsigned long long>(g_layer_hash[i][5]));
        }
        for (size_t i = 0; i < now.size(); ++i)
            std::printf("    seed %llu rivers: %d segments, %016llx\n", static_cast<unsigned long long>(now[i].first),
                        g_river_count[i], static_cast<unsigned long long>(g_river_hash[i]));
        std::printf("    seed 0's first trees, bit-exact:\n%s", g_seed0_trees.c_str());
        std::printf("\n  Saves store edits as absolute density against the base\n");
        std::printf("  terrain, so a world that changes under them corrupts them.\n");
        std::printf("  Either revert the change, or bump kGeneratorVersion in\n");
        std::printf("  worldgen/generator_version.h and then run:  validate --bless\n");
        return 1;
    }

    std::printf("golden gate: %d seeds pinned at generator_version %d, all matching\n",
                static_cast<int>(now.size()), kGeneratorVersion);
    if (std::getenv("VALIDATE_LAYER_HASHES")) {
        for (size_t i = 0; i < now.size(); ++i) {
            std::printf("    seed %llu: %016llx %016llx %016llx %016llx %016llx %016llx\n",
                        static_cast<unsigned long long>(now[i].first),
                        static_cast<unsigned long long>(g_layer_hash[i][0]),
                        static_cast<unsigned long long>(g_layer_hash[i][1]),
                        static_cast<unsigned long long>(g_layer_hash[i][2]),
                        static_cast<unsigned long long>(g_layer_hash[i][3]),
                        static_cast<unsigned long long>(g_layer_hash[i][4]),
                        static_cast<unsigned long long>(g_layer_hash[i][5]));
        }
        for (size_t i = 0; i < now.size(); ++i)
            std::printf("    seed %llu rivers: %d segments, %016llx\n", static_cast<unsigned long long>(now[i].first),
                        g_river_count[i], static_cast<unsigned long long>(g_river_hash[i]));
        std::printf("    seed 0's first trees, bit-exact:\n%s", g_seed0_trees.c_str());
    }
    return 0;
}

// Pin the current world. Refuses the one case that would make the gate
// meaningless: writing moved hashes back at a version that has not changed,
// which is "make the red build green" with extra steps.
static int run_bless(const WorldParams& wp, const ArchetypeTable& table,
                     const AssignParams& ap) {
    Golden g;
    const bool had = load_golden(g);
    std::vector<std::pair<uint64_t, uint64_t> > now;
    golden_hashes(wp, table, ap, now);

    if (had && g.generator_version == kGeneratorVersion &&
        golden_moved_count(g, now) > 0) {
        std::printf("refusing to bless: generator_version is still %d.\n",
                    kGeneratorVersion);
        std::printf("  These hashes are a different world from the ones already\n");
        std::printf("  pinned at that version, and pinning both under one number\n");
        std::printf("  is what the number exists to prevent.\n");
        std::printf("  Bump kGeneratorVersion in worldgen/generator_version.h\n");
        std::printf("  first -- or revert, if the change was not meant to move\n");
        std::printf("  the world.\n");
        return 1;
    }

    g.generator_version = kGeneratorVersion;
    g.seeds = now;
    if (!write_golden(g)) {
        std::printf("FAILED to write %s\n", kGoldenPath);
        return 1;
    }
    std::printf("blessed %d golden seeds at generator_version %d -> %s\n",
                static_cast<int>(g.seeds.size()), g.generator_version, kGoldenPath);
    return 0;
}

static void line(const char* name, bool ok, const char* detail) {
    std::printf("  %-18s %-6s %s\n", name, ok ? "PASS" : "FAIL", detail);
}

int main(int argc, char** argv) {
    int  nseeds = 200;
    bool sweep = false;
    bool sweep_cells = false;
    bool sweep_bands = false;
    bool sweep_w = false;
    bool detail = false;
    bool dump = false;
    uint64_t dump_world_seed = 0;
    bool sheet = false;
    bool adjacency = false;
    bool bless = false;
    // M2: the gate on its own, which is what the build runs. Eight seeds,
    // no 200-seed sweep, no contact sheet -- it has to be cheap enough to
    // sit on every build that touches worldgen/.
    bool golden_only = false;
    bool relief = false;
    bool closeup = false;
    bool components = false;
    bool cave_access = false;
    bool entrances_probe = false;
    bool tree_quantiles = false;
    bool tree_reasons = false;
    bool river_water = false;
    bool spawns = false;
    bool flatness = false;
    bool tree_sites = false;
    uint64_t tree_sites_seed = 0;
    float tree_sites_cx = 0.0f, tree_sites_cz = 0.0f;   // --tree-sites-at: search round here
    bool height_line = false;                            // --height-line x0 z0 x1 z1: raw seed 0, every 2 m
    float hl[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    bool site_list = false;                              // --site-list <seed>: every layer 11 site, raw seed
    unsigned long long site_list_seed = 0;
    bool entrance_section = false;
    bool cave_sites = false;
    bool rock_sites = false;
    unsigned long long rock_sites_seed = 0;
    unsigned long long cave_sites_seed = 0;
    bool section = false;
    uint64_t section_seed = 0;
    float section_width = 4000.0f;
    bool land_sweep = false;
    bool no_wall = false;   // ADR-015 decision 3's A/B: the ring is not built
    bool site_reasons = false;
    float land_target = -1.0f;
    uint64_t closeup_seed = 0;
    int  tile = 192;
    const char* sheet_path = "build/contact_sheet.bmp";
    WorldParams wp;
    AssignParams ap;
    // BIOMES_L0, the engine's and the viewer's own layer 0 spec (one parser,
    // worldgen::apply_param_spec), so a sweep reads the same keys; any flag
    // after it on the command line still wins.
    if (const char* l0 = std::getenv("BIOMES_L0")) {
        const int n = apply_param_spec(wp, l0);
        if (n > 0) std::printf("BIOMES_L0: %d setting%s applied (%s)\n", n, n == 1 ? "" : "s", l0);
    }

    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--seeds") && i + 1 < argc)       nseeds = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--grid") && i + 1 < argc)   wp.grid = std::atoi(argv[++i]);
        // ADR-021 phase 2: the disc and the land separately. --radius 10000
        // with the shipping land radius is the pre-v38 world bit for bit.
        else if (!std::strcmp(argv[i], "--radius") && i + 1 < argc) wp.radius = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--land-radius") && i + 1 < argc) wp.land_radius = static_cast<float>(std::atof(argv[++i]));
        // ADR-021 decision 3, the regime's radial bias: off, or its two
        // amplitudes (std at the centre, std through the middle and out) and
        // its two knots (shares of the land's area).
        else if (!std::strcmp(argv[i], "--no-regime-bias"))         wp.regime_bias = false;
        else if (!std::strcmp(argv[i], "--regime-bias") && i + 2 < argc) {
            wp.regime_bias_centre = static_cast<float>(std::atof(argv[++i]));
            wp.regime_bias_outer = static_cast<float>(std::atof(argv[++i]));
        }
        else if (!std::strcmp(argv[i], "--regime-bias-land") && i + 1 < argc)
            wp.regime_bias_land = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--regime-bias-t") && i + 2 < argc) {
            wp.regime_bias_inner_t = static_cast<float>(std::atof(argv[++i]));
            wp.regime_bias_outer_t = static_cast<float>(std::atof(argv[++i]));
        }
        else if (!std::strcmp(argv[i], "--regime-bias-rim") && i + 1 < argc)
            wp.regime_bias_rim_t = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--w") && i + 1 < argc)      wp.danger_w = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--contiguity") && i + 1 < argc) ap.contiguity_bonus = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--repair") && i + 1 < argc)    ap.repair_passes = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--repair-danger") && i + 1 < argc) ap.repair_danger_weight = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--offset") && i + 1 < argc) wp.land_offset = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--sweep"))                  sweep = true;
        else if (!std::strcmp(argv[i], "--detail"))                 detail = true;
        else if (!std::strcmp(argv[i], "--mode") && i + 1 < argc)   ap.quota_mode = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--cellarea") && i + 1 < argc) wp.cell_area_target = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--land-cell-share") && i + 1 < argc) wp.land_cell_share = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--sweep-cells"))            sweep_cells = true;
        else if (!std::strcmp(argv[i], "--sweep-bands"))            sweep_bands = true;
        else if (!std::strcmp(argv[i], "--sweep-w"))                sweep_w = true;
        else if (!std::strcmp(argv[i], "--contact-sheet"))          sheet = true;
        else if (!std::strcmp(argv[i], "--out") && i + 1 < argc)    sheet_path = argv[++i];
        else if (!std::strcmp(argv[i], "--tile") && i + 1 < argc)   tile = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--test-adjacency"))         adjacency = true;
        else if (!std::strcmp(argv[i], "--bless"))                  bless = true;
        else if (!std::strcmp(argv[i], "--golden"))                 golden_only = true;
        else if (!std::strcmp(argv[i], "--relief"))                 relief = true;
        else if (!std::strcmp(argv[i], "--components"))              components = true;
        else if (!std::strcmp(argv[i], "--cave-access"))             cave_access = true;
        else if (!std::strcmp(argv[i], "--entrances"))               entrances_probe = true;
        else if (!std::strcmp(argv[i], "--tree-quantiles"))          tree_quantiles = true;
        else if (!std::strcmp(argv[i], "--tree-reasons"))            tree_reasons = true;
        else if (!std::strcmp(argv[i], "--river-water"))             river_water = true;
        else if (!std::strcmp(argv[i], "--spawns"))                  spawns = true;
        else if (!std::strcmp(argv[i], "--flatness"))                flatness = true;
        else if (!std::strcmp(argv[i], "--tree-sites") && i + 1 < argc) {
            tree_sites = true;
            tree_sites_seed = std::strtoull(argv[++i], nullptr, 10);
        }
        else if (!std::strcmp(argv[i], "--height-line") && i + 4 < argc) {
            height_line = true;
            for (int k = 0; k < 4; ++k) hl[k] = static_cast<float>(std::atof(argv[++i]));
        }
        else if (!std::strcmp(argv[i], "--site-list") && i + 1 < argc) {
            site_list = true;
            site_list_seed = std::strtoull(argv[++i], nullptr, 10);
        }
        else if (!std::strcmp(argv[i], "--tree-sites-at") && i + 2 < argc) {
            tree_sites_cx = static_cast<float>(std::atof(argv[++i]));
            tree_sites_cz = static_cast<float>(std::atof(argv[++i]));
        }
        else if (!std::strcmp(argv[i], "--entrance-section") && i + 1 < argc) {
            entrance_section = true;
            section_seed = std::strtoull(argv[++i], nullptr, 10);
        }
        else if (!std::strcmp(argv[i], "--section") && i + 1 < argc) {
            section = true;
            section_seed = std::strtoull(argv[++i], nullptr, 10);
        }
        else if (!std::strcmp(argv[i], "--section-width") && i + 1 < argc)
            section_width = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--closeup") && i + 1 < argc) {
            closeup = true;
            closeup_seed = std::strtoull(argv[++i], nullptr, 10);
        }
        else if (!std::strcmp(argv[i], "--danger-centre") && i + 1 < argc) wp.danger_centre_boost = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--danger-band") && i + 1 < argc) wp.danger_band = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--danger-band-feat") && i + 1 < argc) wp.danger_band_freq = 1.0f / static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--danger-feat") && i + 1 < argc) wp.danger_freq = 1.0f / static_cast<float>(std::atof(argv[++i]));
        // The islandness lever. Land fraction sits just above the percolation
        // threshold at the shipping 0.17, which is why every seed is a single
        // continent; see README section 8. Sweeping this moves the world, so
        // the land-fraction and golden checks will go red -- that is the gate
        // working, not a reason to --bless.
        else if (!std::strcmp(argv[i], "--land-offset") && i + 1 < argc) wp.land_offset = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--land-target") && i + 1 < argc) {
            land_target = static_cast<float>(std::atof(argv[++i])) / 100.0f;
        }
        else if (!std::strcmp(argv[i], "--land-sweep")) land_sweep = true;
        // Layer 0 prototype (docs/worldgen-design.md, "Layer 0, proposed").
        // Every default is today's world; any of these moves the golden
        // hashes, which is the gate working, not a reason to --bless.
        else if (!std::strcmp(argv[i], "--centre-floor") && i + 1 < argc) wp.centre_floor = static_cast<float>(std::atof(argv[++i]));
        // ADR-015 phase 1. Each is the A/B for one decision on its own, which
        // is how the inverted world was measured a piece at a time.
        else if (!std::strcmp(argv[i], "--invert"))                       wp.danger_invert = true;
        else if (!std::strcmp(argv[i], "--no-wall"))                      no_wall = true;
        // ADR-015 decision 6's two A/Bs, deliberately separate: --no-sites
        // places no records at all (what the BUFFER pin must notice) and
        // --no-site-stamp keeps every record and leaves the ground alone
        // (what the SAMPLED half must notice, and mostly does not).
        else if (!std::strcmp(argv[i], "--site-reasons"))                 site_reasons = true;
        else if (!std::strcmp(argv[i], "--no-sites"))                     wp.sites = false;
        // ADR-021 decision 4 (revised): the mountains, off.
        else if (!std::strcmp(argv[i], "--no-mountains"))                 wp.mountains = false;
        else if (!std::strcmp(argv[i], "--no-site-stamp"))                wp.site_stamp = false;
        else if (!std::strcmp(argv[i], "--no-site-flatten"))              wp.site_flatten = false;
        else if (!std::strcmp(argv[i], "--no-roughness"))                 wp.roughness = false;
        else if (!std::strcmp(argv[i], "--no-detail-land"))               wp.detail_land = false;
        else if (!std::strcmp(argv[i], "--no-wall-noise"))                wp.wall_noise = false;
        else if (!std::strcmp(argv[i], "--no-wall-face"))                 wp.wall_face = false;
        else if (!std::strcmp(argv[i], "--no-talus"))                     wp.wall_talus = false;
        else if (!std::strcmp(argv[i], "--no-invert"))                    wp.danger_invert = false;
        else if (!std::strcmp(argv[i], "--r-land") && i + 1 < argc)       wp.r_land = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--centre-radius") && i + 1 < argc) wp.centre_radius = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--dome") && i + 1 < argc)         wp.dome_amp = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--fine-feat") && i + 1 < argc)    wp.fine_freq = 1.0f / static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--fine-octaves") && i + 1 < argc) wp.fine_octaves = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--fine-weight") && i + 1 < argc)  wp.fine_weight = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--fine-regime") && i + 1 < argc)  wp.fine_regime = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--regime-feat") && i + 1 < argc)  wp.regime_freq = 1.0f / static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--regime-octaves") && i + 1 < argc) wp.regime_octaves = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--regime-mean") && i + 1 < argc)  wp.regime_mean = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--regime-amp") && i + 1 < argc)   wp.regime_amp = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--regime-draw"))                  wp.regime_draw = true;
        else if (!std::strcmp(argv[i], "--regime-feat-range") && i + 2 < argc) {
            wp.regime_size_lo = static_cast<float>(std::atof(argv[++i]));
            wp.regime_size_hi = static_cast<float>(std::atof(argv[++i]));
        }
        else if (!std::strcmp(argv[i], "--regime-mean-range") && i + 2 < argc) {
            wp.regime_mean_lo = static_cast<float>(std::atof(argv[++i]));
            wp.regime_mean_hi = static_cast<float>(std::atof(argv[++i]));
        }
        else if (!std::strcmp(argv[i], "--regime-amp-range") && i + 2 < argc) {
            wp.regime_amp_lo = static_cast<float>(std::atof(argv[++i]));
            wp.regime_amp_hi = static_cast<float>(std::atof(argv[++i]));
        }
        else if (!std::strcmp(argv[i], "--caves"))                   wp.placed_caves = true;
        else if (!std::strcmp(argv[i], "--no-caves"))                wp.placed_caves = false;
        else if (!std::strcmp(argv[i], "--shelf-depth") && i + 1 < argc)  wp.shelf_depth = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--shelf-width") && i + 1 < argc)  wp.shelf_width = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--shelf-regime") && i + 1 < argc) wp.shelf_regime = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--knee"))                         wp.knee = true;
        else if (!std::strcmp(argv[i], "--knee-k") && i + 1 < argc)       wp.knee_k = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--knee-c") && i + 1 < argc)       wp.knee_c = static_cast<float>(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--cave-sites") && i + 1 < argc) {
            cave_sites = true;
            cave_sites_seed = std::strtoull(argv[++i], nullptr, 10);
        }
        else if (!std::strcmp(argv[i], "--rock-sites") && i + 1 < argc) {
            rock_sites = true;
            rock_sites_seed = std::strtoull(argv[++i], nullptr, 10);
        }
        else if (!std::strcmp(argv[i], "--dump-seeds") && i + 1 < argc) {
            dump_world_seed = std::strtoull(argv[++i], nullptr, 10);
            dump = true;
        }
    }

    ArchetypeTable table;
    try {
        table = load_archetypes("worldgen/data/archetypes.json");
    } catch (const std::exception& e) {
        std::printf("FAILED to load archetypes: %s\n", e.what());
        return 1;
    }
    // ADR-015 decision 3's A/B. Clearing `present` is the whole switch: the
    // radius is not solved, the crest is not solved, wall_apply does nothing
    // and every placement layer's wall_near returns false.
    if (no_wall) table.wall.present = false;
    if (!wp.sites) table.sites.present = false;
    std::printf("archetypes: %d biomes, invariants OK%s\n", static_cast<int>(table.size()),
                no_wall ? " (wall OFF)" : "");

    if (rock_sites) {
        // The nearest rock of every KIND to one seed's spawn: for a --cam.
        // An ore node is a thing a player walks to, so it has to be findable
        // from outside the engine -- the trees have --tree-sites and the
        // caves --cave-sites for the same reason. Walked outward in rings of
        // the kind's own cells, so a rare kind costs its own search and not
        // the others'.
        const SeedWorld rw = build_world(rock_sites_seed, wp, table, ap);
        const SpawnPoint sp = find_spawn(rw, wp, table);
        std::printf("seed %llu: spawn (%.0f, %.0f), %d rock kinds\n", (unsigned long long)rock_sites_seed,
                    sp.x, sp.z, static_cast<int>(table.rocks.kinds.size()));
        for (size_t k = 0; k < table.rocks.kinds.size(); ++k) {
            const RockKind& rk = table.rocks.kinds[k];
            const int ci = static_cast<int>(std::floor(sp.x / rk.cell));
            const int cj = static_cast<int>(std::floor(sp.z / rk.cell));
            const int reach = static_cast<int>(std::ceil(6000.0f / rk.cell));
            RockInstance best;
            float bd = 1.0e30f;
            for (int ring = 0; ring <= reach && bd > 1.0e29f; ++ring) {
                for (int j = cj - ring; j <= cj + ring; ++j) {
                    for (int i = ci - ring; i <= ci + ring; ++i) {
                        if (ring > 0 && std::abs(i - ci) != ring && std::abs(j - cj) != ring) continue;
                        RockInstance one;
                        if (!rock_at_cell(rw, wp, table, static_cast<int>(k), i, j, one)) continue;
                        const float dx = one.x - sp.x, dz = one.z - sp.z;
                        const float dd = dx * dx + dz * dz;
                        if (dd < bd) { bd = dd; best = one; }
                    }
                }
            }
            if (bd > 1.0e29f) { std::printf("  %-16s none within 6 km\n", rk.name.c_str()); continue; }
            std::printf("  %-16s (%.1f, %.1f, %.1f) %.1f m across, %s, %.0f m from spawn"
                        "  --cam %.1f %.1f %.1f 0 -0.25\n",
                        rk.name.c_str(), best.x, best.y, best.z, best.size,
                        table[best.biome].name.c_str(), std::sqrt(bd),
                        best.x, best.y + 6.0f, best.z + 14.0f);
        }
        return 0;
    }

    if (cave_sites) {
        // Every placed cave of one seed, nearest the spawn first: for a --cam.
        // Placed caves only exist with --caves (until v19 ships them).
        const SeedWorld cw = build_world(cave_sites_seed, wp, table, ap);
        const SpawnPoint sp = find_spawn(cw, wp, table);
        std::vector<std::pair<float, int> > order;
        for (size_t m = 0; m < cw.caves.size(); ++m) {
            const float dx = cw.caves[m].x - sp.x, dz = cw.caves[m].z - sp.z;
            order.push_back(std::make_pair(std::sqrt(dx * dx + dz * dz), static_cast<int>(m)));
        }
        std::sort(order.begin(), order.end());
        std::printf("seed %llu: %d caves, spawn (%.0f, %.0f)\n", (unsigned long long)cave_sites_seed,
                    static_cast<int>(cw.caves.size()), sp.x, sp.z);
        for (size_t b = 0; b < cw.cave_unfilled.size(); ++b)
            if (table[b].cave_per_km2 > 0.0f)
                std::printf("%s: %d caves, %d cells owed one and got none\n", table[b].name.c_str(),
                            static_cast<int>(std::count_if(cw.caves.begin(), cw.caves.end(),
                                [&](const SeedWorld::Cave& c) { return c.biome == static_cast<int>(b); })),
                            cw.cave_unfilled[b]);
        std::printf("unfilled cells' failed spots: outside %d, biome %d, sea %d, slope %d, river %d, flat %d, shape %d\n",
                    cw.cave_reject[0], cw.cave_reject[1], cw.cave_reject[2], cw.cave_reject[3],
                    cw.cave_reject[4], cw.cave_reject[5], cw.cave_reject[6]);
        // Every breached cave first: which capsule (of how many) and by how much.
        for (size_t m = 0; m < cw.caves.size(); ++m) {
            const SeedWorld::Cave& c = cw.caves[m];
            for (int k = c.sealed ? 0 : 2; k < c.seg_count; ++k) {
                if (!c.sealed && static_cast<float>(k - 1) * table.caves.segment <=
                                     2.0f * cw.entrances[static_cast<size_t>(c.seg_begin)].ra) continue;
                const SeedWorld::EntranceSeg& e = cw.entrances[static_cast<size_t>(c.seg_begin + k)];
                const float dx = e.bx - e.ax, dy = e.by - e.ay, dz = e.bz - e.az;
                const int steps = 1 + static_cast<int>(std::sqrt(dx * dx + dy * dy + dz * dz));
                float worst = 1.0e9f;
                for (int q = (steps + 3) / 4; q <= steps; ++q) {
                    const float t = static_cast<float>(q) / static_cast<float>(steps);
                    const float px = e.ax + dx * t, py = e.ay + dy * t, pz = e.az + dz * t;
                    const float r = e.ra + (e.rb - e.ra) * t + wp.entrance_falloff + cw.cave_wall_amp;
                    int bio[8];
                    float bw[8];
                    const int nb = biome_mix(cw, wp, px, pz, bio, bw);
                    float ov = 0.0f;
                    for (int b2 = 0; b2 < nb; ++b2) ov += bw[b2] * table[bio[b2]].overhang_strength;
                    const float rr = std::sqrt(px * px + pz * pz) / wp.radius;
                    const float c2 = terrain_height(cw, wp, table, px, pz, rr) - ov * wp.overhang_scale - (py + r);
                    if (c2 < worst) worst = c2;
                }
                if (worst < 1.0f)
                    std::printf("  BREACH %s cave at (%.0f, %.0f): capsule %d of %d (r %.1f..%.1f, length %.1f), cover %.2f m\n",
                                table[c.biome].name.c_str(), c.x, c.z, k, c.seg_count, e.ra, e.rb,
                                std::sqrt(dx * dx + dy * dy + dz * dz), worst);
            }
        }
        for (size_t o = 0; o < order.size() && o < 40; ++o) {
            const SeedWorld::Cave& c = cw.caves[order[o].second];
            std::printf("  %-9s %5.0f m from spawn  mouth (%.1f, %.1f, %.1f) heading (%.2f, %.2f)  "
                        "tunnel %3.0f m  floor %5.1f (%4.1f m down)  chamber (%.1f, %.1f, %.1f)  %d capsules%s\n",
                        table[c.biome].name.c_str(), order[o].first, c.x, c.y, c.z, c.hx, c.hz, c.length,
                        c.floor_y, c.y - c.floor_y, c.cx, c.cy, c.cz, c.seg_count, c.sealed ? "  SEALED" : "");
        }
        return 0;
    }

    // M2: the gate and the pin, both on their own. These return straight out
    // -- the 200-seed sweep below asks a different question (is this world any
    // good) from the one the build asks (is this the world that is pinned).
    if (golden_only) return run_golden_gate(wp, table, ap);
    if (bless)       return run_bless(wp, table, ap);

    if (entrance_section) {
        // Slice vertically through the first mouth of this seed. Narrow by
        // default: a shaft throat is 2.4 m, so the contact sheet's 87 m per
        // pixel would not show it at all.
        const SeedWorld sw = build_world(section_seed, wp, table, ap);
        if (sw.entrance_mouths.empty()) {
            std::printf("seed %llu has no entrances\n",
                        static_cast<unsigned long long>(section_seed));
            return 1;
        }
        const SeedWorld::EntranceMouth& em = sw.entrance_mouths[0];
        const int W = 1400, H = 700;
        std::printf("entrance section, seed %llu, mouth at (%.0f, %.0f) surface %.0f m, "
                    "reaching cave air %.0f m down, %.0f m wide\n",
                    static_cast<unsigned long long>(section_seed), em.x, em.z, em.y,
                    em.reach, section_width);
        std::vector<unsigned char> img(static_cast<size_t>(W) * H * 3, 0);
        const float ylo = em.y - em.reach - 70.0f, yhi = em.y + 30.0f;
        // Equal metres per pixel on both axes: W/H times the vertical span.
        const float xspan = (yhi - ylo) * static_cast<float>(W) / static_cast<float>(H);
        render_shaft_profile(sw, wp, table, 0, ylo, yhi, xspan, img, W, H);
        if (!write_bmp(sheet_path, W, H, img)) {
            std::printf("FAILED to write %s\n", sheet_path);
            return 1;
        }
        std::printf("wrote %s\n", sheet_path);
        return 0;
    }

    if (site_reasons) {
        // Where layer 11's candidates go, per kind. The caves and the trees
        // have the same, and for the same reason: a count that comes up
        // short says nothing about which test took it.
        const char* names[SeedWorld::kSiteRejects] =
            {"where", "no land", "claimed", "biome", "river", "cave", "slope", "sea", "ridge"};
        const int ns = std::min(nseeds, 24);
        std::vector<long> hist(table.sites.kinds.size() * SeedWorld::kSiteRejects, 0);
        std::vector<long> kept(table.sites.kinds.size(), 0);
        std::vector<long> cands(table.sites.kinds.size(), 0);
        long seen = 0;
        for (int sd = 0; sd < ns; ++sd) {
            const SeedWorld w = build_world(0x5EEDull * 1000003ull + static_cast<uint64_t>(sd), wp, table, ap);
            for (size_t k = 0; k < table.sites.kinds.size(); ++k) {
                kept[k] += k < w.site_count.size() ? w.site_count[k] : 0;
                cands[k] += k < w.site_cands.size() ? w.site_cands[k] : 0;
                if (k == 0) seen += w.site_overlap_seen;
                for (int r = 0; r < SeedWorld::kSiteRejects; ++r)
                    hist[k * SeedWorld::kSiteRejects + r] +=
                        w.site_reject[k * SeedWorld::kSiteRejects + r];
            }
        }
        std::printf("site candidates over %d seeds, per kind (kept, then why the rest went)\n", ns);
        for (size_t k = 0; k < table.sites.kinds.size(); ++k) {
            long tot = kept[k];
            for (int r = 0; r < SeedWorld::kSiteRejects; ++r) tot += hist[k * SeedWorld::kSiteRejects + r];
            std::printf("  %-18s %5.1f kept of %6.1f candidates of %7.1f tried: ",
                        table.sites.kinds[k].name.c_str(),
                        double(kept[k]) / ns, double(cands[k]) / ns, double(tot) / ns);
            for (int r = 0; r < SeedWorld::kSiteRejects; ++r) {
                const long v = hist[k * SeedWorld::kSiteRejects + r];
                if (v > 0) std::printf("%s %.1f  ", names[r], double(v) / ns);
            }
            std::printf("\n");
        }
        std::printf("  overlaps seen inside build_sites, summed over both passes: %ld\n", seen);
        return 0;
    }

    if (entrances_probe) {
        // Walk each stored trunk from its mouth to its tip and ask the carved
        // density whether the tube is open the whole way. build_entrances
        // guarantees the walk ENDED in air; what this checks is that the carve
        // then actually opened what the walk traced, which is a different
        // claim and the one a player experiences.
        std::printf("entrances over %d seeds\n", nseeds);
        int total = 0, pinched = 0, mouth_sealed = 0, mouth_shallow = 0;
        double sum_reach = 0.0;
        int min_count = 1 << 30, max_count = 0;
        double sum_count = 0.0, sum_depth = 0.0, sum_tries = 0.0;
        for (int sd = 0; sd < nseeds; ++sd) {
            // Same seed derivation as the gate, so the two sets of numbers
            // describe the same 200 worlds.
            const SeedWorld cw = build_world(0x5EEDull * 1000003ull + static_cast<uint64_t>(sd), wp, table, ap);
            min_count = std::min(min_count, cw.entrance_count);
            max_count = std::max(max_count, cw.entrance_count);
            sum_count += cw.entrance_count;
            sum_tries += cw.entrance_tries_used;

            // Segments are emitted trunk-first per entrance, but trunks and
            // branches are interleaved in one list, so walk every segment and
            // test its midpoint rather than trying to reconstruct the trunks.
            for (size_t m = 0; m < cw.entrances.size(); ++m) {
                const SeedWorld::EntranceSeg& e = cw.entrances[m];
                const float mx = 0.5f * (e.ax + e.bx);
                const float my = 0.5f * (e.ay + e.by);
                const float mz = 0.5f * (e.az + e.bz);
                const float rr = std::sqrt(mx * mx + mz * mz) / wp.radius;
                const float surf = terrain_height(cw, wp, table, mx, mz, rr);
                if (my > surf) continue;          // above ground; nothing to open
                ++total;
                if (terrain_density(cw, wp, table, mx, my, mz) > 0.0f) ++pinched;
                sum_depth = sum_depth + (surf - my);
            }

            // And at each mouth: does the hole break the surface? Testing a
            // straight column would be wrong -- a shaft is tilted up to 0.85
            // lateral metres per metre of drop, so it leaves a plumb line
            // within a few metres and the rock beside it is not a seal.
            // What matters is that the ground directly under the mouth is open.
            for (size_t m = 0; m < cw.entrance_mouths.size(); ++m) {
                const SeedWorld::EntranceMouth& em = cw.entrance_mouths[m];
                sum_reach += em.reach;
                if (terrain_density(cw, wp, table, em.x, em.y - 1.0f, em.z) > 0.0f) ++mouth_sealed;
                if (terrain_density(cw, wp, table, em.x, em.y - 4.0f, em.z) > 0.0f) ++mouth_shallow;
            }
        }
        std::printf("trunks per seed: min %d  mean %.1f  max %d  (target %d, mean tries %.0f of %d)\n",
                    min_count, sum_count / nseeds, max_count,
                    wp.entrance_target, sum_tries / nseeds, wp.entrance_tries);
        std::printf("subsurface shaft segments: %d, still solid at the midpoint: %d (%.2f%%)\n",
                    total, pinched, total > 0 ? 100.0 * pinched / total : 0.0);
        std::printf("mean depth of a shaft segment: %.1f m\n",
                    total > 0 ? sum_depth / total : 0.0);
        std::printf("mouths: %.0f total, solid 1 m under the lip: %d, solid 4 m under: %d\n",
                    sum_count, mouth_sealed, mouth_shallow);
        std::printf("mean reach: a shaft finds cave air %.0f m below the surface\n",
                    sum_count > 0.0 ? sum_reach / sum_count : 0.0);
        return 0;
    }

    if (height_line) {
        // terrain_height along a line on the engine's seed 0, every 2 m, at
        // full detail (voxel 0): what the heightfield itself holds, so a
        // shape in the field can be told from what the mesher makes of it.
        const SeedWorld w = build_world(0, wp, table, ap);
        const float dx = hl[2] - hl[0], dz = hl[3] - hl[1];
        const float L = std::sqrt(dx * dx + dz * dz);
        const int n = static_cast<int>(L / 2.0f);
        for (int k = 0; k <= n; ++k) {
            const float t = n > 0 ? static_cast<float>(k) / n : 0.0f;
            const float x = hl[0] + dx * t, z = hl[1] + dz * t;
            std::printf("%7.1f  %8.2f\n", L * t, terrain_height(w, wp, table, x, z, std::sqrt(x * x + z * z) / wp.radius));
        }
        return 0;
    }

    if (site_list) {
        // Every layer 11 site of a RAW seed (the engine's), kind and middle,
        // with the level -- to frame a still on one, or on two together.
        const SeedWorld w = build_world(site_list_seed, wp, table, ap);
        for (size_t i = 0; i < w.sites.size(); ++i) {
            const SeedWorld::Site& st = w.sites[i];
            std::printf("%-18s (%.0f, %.1f, %.0f)\n", table.sites.kinds[static_cast<size_t>(st.kind)].name.c_str(),
                        st.x, st.level, st.z);
        }
        // And the ten layer 5 segments (the dry valleys) nearest the spawn,
        // their middles, widths and depths -- to frame a still on one.
        std::vector<std::pair<float, size_t> > rs;
        for (size_t i = 0; i < w.rivers.size(); ++i) {
            const SeedWorld::RiverSeg& r = w.rivers[i];
            const float mx = 0.5f * (r.ax + r.bx) - w.spawn.x, mz = 0.5f * (r.az + r.bz) - w.spawn.z;
            rs.push_back(std::make_pair(mx * mx + mz * mz, i));
        }
        std::sort(rs.begin(), rs.end());
        for (size_t k = 0; k < rs.size() && k < 10; ++k) {
            const SeedWorld::RiverSeg& r = w.rivers[rs[k].second];
            std::printf("valley             (%.0f, %.0f) to (%.0f, %.0f), %.1f m wide, %.1f m deep, %.0f m from the spawn\n",
                        r.ax, r.az, r.bx, r.bz, r.width, r.depth, std::sqrt(rs[k].first));
        }
        return 0;
    }

    if (tree_sites) {
        // Where to point a camera: the nearest tree of every species to the
        // origin, and the densest 32 m square within 2 km. Seed as the engine
        // builds it (WorldGpu uses the raw seed, 0 by default).
        const SeedWorld w = build_world(tree_sites_seed, wp, table, ap);
        const float cell = table.trees.cell;
        const size_t ns = table.trees.species.size();
        std::vector<float> best_d(ns, 3.4e38f);
        std::vector<TreeInstance> best_t(ns);
        std::vector<TreeInstance> tall_t(ns);   // the tallest of each species in the search
        std::vector<float> tall_h(ns, 0.0f);
        const float cx = tree_sites_cx, cz = tree_sites_cz;
        const int ci = static_cast<int>(std::floor(cx / cell)), cj = static_cast<int>(std::floor(cz / cell));
        int dense_n = 0;
        float dense_x = 0.0f, dense_z = 0.0f;
        const int span = static_cast<int>(2000.0f / cell);
        std::vector<TreeInstance> ts;
        for (int tj = cj - span; tj < cj + span; tj += 8) {
            for (int ti = ci - span; ti < ci + span; ti += 8) {
                ts.clear();
                trees_in_cells(w, wp, table, ti, tj, ti + 8, tj + 8, ts);
                if (static_cast<int>(ts.size()) > dense_n) {
                    dense_n = static_cast<int>(ts.size());
                    dense_x = (ti + 4) * cell;
                    dense_z = (tj + 4) * cell;
                }
                for (size_t k = 0; k < ts.size(); ++k) {
                    const float d = std::sqrt((ts[k].x - cx) * (ts[k].x - cx) + (ts[k].z - cz) * (ts[k].z - cz));
                    if (d < best_d[ts[k].species]) { best_d[ts[k].species] = d; best_t[ts[k].species] = ts[k]; }
                    if (ts[k].height > tall_h[ts[k].species]) { tall_h[ts[k].species] = ts[k].height; tall_t[ts[k].species] = ts[k]; }
                }
            }
        }
        std::printf("seed %llu: densest 32 m square within 2 km holds %d trees, centred (%.0f, %.0f)\n",
                    static_cast<unsigned long long>(tree_sites_seed), dense_n, dense_x, dense_z);
        for (size_t s = 0; s < ns; ++s) {
            if (best_d[s] > 1e30f) { std::printf("  %-8s none within 2 km\n", table.trees.species[s].name.c_str()); continue; }
            const TreeInstance& t = best_t[s];
            std::printf("  %-8s at (%.1f, %.1f, %.1f), %.1f m tall, %.0f m from (%.0f, %.0f); tallest %.1f m at (%.1f, %.1f, %.1f)\n",
                        table.trees.species[s].name.c_str(), t.x, t.y, t.z, t.height, best_d[s], cx, cz,
                        tall_t[s].height, tall_t[s].x, tall_t[s].y, tall_t[s].z);
        }
        return 0;
    }

    if (river_water) {
        // ADR-021 phase 0: how much drainage runs above sea level (which is
        // DRY channel today -- RiverSeg has no water level), how steeply it
        // falls (waterfall candidates), and the basins the priority flood
        // filled (the lake budget). Measurement only; asserts nothing. The
        // engine's own seed 0 (raw, unsalted) is listed first for a --cam.
        const float step = 2.0f * wp.radius / river_grid_n(wp);
        {
            const SeedWorld w = build_world(0, wp, table, ap);
            std::vector<int> idx(w.rivers.size());
            for (size_t k = 0; k < idx.size(); ++k) idx[k] = static_cast<int>(k);
            std::sort(idx.begin(), idx.end(), [&](int a, int b) { return w.river_seg_level[a] > w.river_seg_level[b]; });
            std::printf("raw seed 0: %zu segments; the highest (level on the filled surface):\n", w.rivers.size());
            for (size_t k = 0; k < idx.size() && k < 6; ++k) {
                const SeedWorld::RiverSeg& r = w.rivers[idx[k]];
                std::printf("  (%.0f, %.0f) level %.1f m, drop %.1f m, width %.0f, depth %.1f   --cam %.0f %.0f %.0f 0 -0.4\n",
                            r.ax, r.az, w.river_seg_level[idx[k]], w.river_seg_drop[idx[k]], r.width, r.depth,
                            r.ax, w.river_seg_level[idx[k]] + 30.0f, r.az + 40.0f);
            }
            std::printf("raw seed 0: %zu basins over 0.5 m\n\n", w.basins.size());
        }
        const int ns = nseeds;
        double segs = 0, a1 = 0, a10 = 0, a50 = 0, d2 = 0, d5 = 0, d10 = 0, lvl_sum = 0;
        double bas = 0, bas_big = 0, bas_area = 0, bas_big_area = 0;
        float bas_max_area = 0.0f, bas_max_depth = 0.0f;
        std::vector<float> levels;
        std::vector<double> per_seed_above;
        for (int sd = 0; sd < ns; ++sd) {
            const SeedWorld w = build_world(0x5EEDull * 1000003ull + static_cast<uint64_t>(sd), wp, table, ap);
            int above = 0;
            for (size_t k = 0; k < w.rivers.size(); ++k) {
                const float L = w.river_seg_level[k], D = w.river_seg_drop[k];
                segs += 1; lvl_sum += L; levels.push_back(L);
                if (L > 1.0f) { ++a1; ++above; }
                if (L > 10.0f) ++a10;
                if (L > 50.0f) ++a50;
                if (D > 2.0f) ++d2;
                if (D > 5.0f) ++d5;
                if (D > 10.0f) ++d10;
            }
            per_seed_above.push_back(above);
            for (size_t b = 0; b < w.basins.size(); ++b) {
                const float area = w.basins[b].cells * step * step;
                bas += 1; bas_area += area;
                if (w.basins[b].cells >= 3 && w.basins[b].depth >= 2.0f) { bas_big += 1; bas_big_area += area; }
                bas_max_area = std::max(bas_max_area, area);
                bas_max_depth = std::max(bas_max_depth, w.basins[b].depth);
            }
        }
        std::sort(levels.begin(), levels.end());
        std::sort(per_seed_above.begin(), per_seed_above.end());
        const double n = std::max(1.0, segs);
        std::printf("over %d seeds (salted), %.1f segments a seed (grid step %.0f m)\n", ns, segs / ns, step);
        std::printf("  level above 1 m: %.1f%%   10 m: %.1f%%   50 m: %.1f%%   median %.1f m, mean %.1f m\n",
                    100 * a1 / n, 100 * a10 / n, 100 * a50 / n, levels.empty() ? 0.0f : levels[levels.size() / 2], lvl_sum / n);
        std::printf("  segments above 1 m a seed: min %.0f, median %.0f, max %.0f\n",
                    per_seed_above.front(), per_seed_above[per_seed_above.size() / 2], per_seed_above.back());
        std::printf("  drop over one segment > 2 m: %.1f%%   > 5 m: %.1f%%   > 10 m: %.1f%%  (%.1f, %.1f, %.1f a seed)\n",
                    100 * d2 / n, 100 * d5 / n, 100 * d10 / n, d2 / ns, d5 / ns, d10 / ns);
        std::printf("  basins (fill > 0.5 m): %.1f a seed, %.2f km2 a seed\n", bas / ns, bas_area / ns * 1e-6);
        std::printf("  basins of 3+ cells and 2+ m deep: %.1f a seed, %.2f km2 a seed\n", bas_big / ns, bas_big_area / ns * 1e-6);
        std::printf("  largest basin %.2f km2, deepest fill %.1f m\n", bas_max_area * 1e-6, bas_max_depth);
        return 0;
    }

    if (tree_reasons) {
        // Where layer 8's candidates go, per biome of the sampled cell's site:
        // the same 32 m squares the trees check samples, over a few seeds.
        const char* names[TREE_REJECT_COUNT] = {"kept", "outside", "no land", "clearing",
            "roll", "shore", "slope", "river", "altitude", "fit roll", "surface", "flat site"};
        const size_t nb = table.size();
        std::vector<std::vector<double> > hist(nb, std::vector<double>(TREE_REJECT_COUNT, 0.0));
        std::vector<double> hsum(nb, 0.0), hn(nb, 0.0);
        const int ns = std::min(nseeds, 12);
        for (int s = 0; s < ns; ++s) {
            const SeedWorld w = build_world(0x5EEDull * 1000003ull + static_cast<uint64_t>(s), wp, table, ap);
            const float cell = table.trees.cell;
            for (size_t c = 0; c < w.pts.size(); ++c) {
                if (w.biome[c] < 0) continue;
                const int ci = static_cast<int>(std::floor(w.pts[c].first / cell));
                const int cj = static_cast<int>(std::floor(w.pts[c].second / cell));
                for (int j = cj - 4; j < cj + 4; ++j) {
                    for (int i = ci - 4; i < ci + 4; ++i) {
                        // Credited to the dominant biome where the candidate
                        // is: the lookup is warped, so the sampled site's own
                        // biome is usually not the ground around it.
                        const float cx = (i + 0.5f) * cell, cz = (j + 0.5f) * cell;
                        int bb[4];
                        float bw[4];
                        const int m = biome_mix(w, wp, cx, cz, bb, bw);
                        if (m == 0) continue;
                        int dom = 0;
                        for (int k = 1; k < m; ++k) if (bw[k] > bw[dom]) dom = k;
                        const int b = bb[dom];
                        TreeInstance t;
                        int why = 0;
                        tree_at_cell(w, wp, table, i, j, t, &why);
                        hist[b][why] += 1.0;
                        if (i == ci && j == cj) {
                            hsum[b] += terrain_height(w, wp, table, cx, cz,
                                                      std::sqrt(cx * cx + cz * cz) / wp.radius);
                            hn[b] += 1.0;
                        }
                    }
                }
            }
        }
        std::printf("layer 8 candidates by outcome, %% of candidate cells, %d seeds\n%-10s %7s", ns, "biome", "mean h");
        for (int r = 0; r < TREE_REJECT_COUNT; ++r) std::printf(" %8s", names[r]);
        std::printf("\n");
        for (size_t b = 0; b < nb; ++b) {
            double tot = 0.0;
            for (int r = 0; r < TREE_REJECT_COUNT; ++r) tot += hist[b][r];
            if (tot <= 0.0) continue;
            std::printf("%-10s %6.0fm", table[b].name.c_str(), hn[b] > 0 ? hsum[b] / hn[b] : 0.0);
            for (int r = 0; r < TREE_REJECT_COUNT; ++r) std::printf(" %7.1f%%", 100.0 * hist[b][r] / tot);
            std::printf("\n");
        }
        return 0;
    }

    if (spawns) {
        // Where find_spawn puts the player, per seed: the engine's start.
        std::vector<float> dist;
        std::vector<float> gap;   // v27: spawn to the ring's face
        int strict = 0;
        double ms = 0.0;
        for (int s = 0; s < nseeds; ++s) {
            const uint64_t seed = 0x5EEDull * 1000003ull + static_cast<uint64_t>(s);
            const SeedWorld sw = build_world(seed, wp, table, ap);
            const auto t0 = std::chrono::steady_clock::now();
            const SpawnPoint sp = find_spawn(sw, wp, table);
            ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            const float d = std::sqrt(sp.x * sp.x + sp.z * sp.z);
            dist.push_back(d);
            if (sp.strict) ++strict;
            // ADR-015 decision 4: which rung of the relax ladder it needed,
            // and what each criterion measured at the point it chose.
            std::string crit;
            for (int c = 0; c < sp.criteria; ++c) {
                char one[48];
                std::snprintf(one, sizeof one, " %s%s%.0f/%d",
                              c < static_cast<int>(table.spawn.require.size())
                                  ? table.spawn.require[c].what.c_str() : "?",
                              sp.met[c] ? " " : " X", sp.measured[c], sp.failed[c]);
                crit += one;
            }
            // v27: HOW FAR THE START IS FROM THE RING, which is what the
            // walk to the wall is made of and which nothing printed. Against
            // the WANDERED radius on the spawn's own bearing, not the nominal
            // one, because that is the face the player walks up to.
            float wall_gap = -1.0f;
            if (sw.r_wall_m > 0.0f) {
                const float rs = std::sqrt(sp.x * sp.x + sp.z * sp.z);
                const float rw = wall_ring_radius(sp.x, sp.z, rs,
                                                            worldgen::wall_params(sw, table));
                wall_gap = rs > rw ? rs - rw : rw - rs;
                gap.push_back(wall_gap);
            }
            std::printf("  seed %3d  (%7.0f, %7.0f)  %5.0f m from centre, ground %5.1f m, calm weight %.2f"
                        "  wall %5.0f m away  relax %d%s  [%s] %d cand of %d tested%s\n",
                        s, sp.x, sp.z, d, sp.ground, sp.weight, wall_gap, sp.relax_used,
                        sp.relaxed_out ? "!" : "", crit.c_str(), sp.candidates, sp.tested,
                        sp.strict ? "" : "  RELAXED");
        }
        std::sort(dist.begin(), dist.end());
        std::printf("start point over %d seeds: %d strict; distance from centre median %.0f m, max %.0f m; "
                    "search %.1f ms a seed\n", nseeds, strict, dist[dist.size() / 2], dist.back(), ms / nseeds);
        if (!gap.empty()) {
            std::sort(gap.begin(), gap.end());
            std::printf("walk to the ring: median %.0f m, min %.0f m, max %.0f m"
                        " (a jog is 5 m/s, so the median is %.0f s)\n",
                        gap[gap.size() / 2], gap.front(), gap.back(),
                        gap[gap.size() / 2] / 5.0f);
        }
        return 0;
    }

    if (flatness) {
        // How flat each biome is at a building's scale: the height RANGE over
        // a pad (its centre and 16 points on rings at half and full radius),
        // at random land points credited to the dominant biome. A pad under
        // 0.5 m of range is buildable as it stands.
        const float pads[3] = {10.0f, 20.0f, 40.0f};   // pad radius, metres
        const size_t nb = table.size();
        std::vector<std::vector<float> > by[3];
        for (int q = 0; q < 3; ++q) by[q].assign(nb, std::vector<float>());
        const float dg = 0.70710678f;
        const float rx[8] = {1.0f, dg, 0.0f, -dg, -1.0f, -dg, 0.0f, dg};
        const float rz[8] = {0.0f, dg, 1.0f, dg, 0.0f, -dg, -1.0f, -dg};
        for (int s = 0; s < nseeds; ++s) {
            const uint64_t seed = 0x5EEDull * 1000003ull + static_cast<uint64_t>(s);
            const SeedWorld sw = build_world(seed, wp, table, ap);
            Rng rng(seed ^ 0xF1A7ull);
            const float R = wp.radius;
            auto hat = [&](float x, float z) {
                return terrain_height(sw, wp, table, x, z, std::sqrt(x * x + z * z) / R);
            };
            for (int k = 0; k < 3000; ++k) {
                const float x = (rng.uniform() * 2.0f - 1.0f) * 0.9f * R;
                const float z = (rng.uniform() * 2.0f - 1.0f) * 0.9f * R;
                if (x * x + z * z > 0.81f * R * R) continue;
                int bio[4];
                float bw[4];
                const int n = biome_mix(sw, wp, x, z, bio, bw);
                if (n == 0) continue;
                int dom = 0;
                for (int m = 1; m < n; ++m) if (bw[m] > bw[dom]) dom = m;
                const float h0 = hat(x, z);
                if (h0 < table.sea_level + 0.5f) continue;
                for (int q = 0; q < 3; ++q) {
                    float lo = h0, hi = h0;
                    for (int ring = 1; ring <= 2; ++ring) {
                        const float rr = pads[q] * 0.5f * static_cast<float>(ring);
                        for (int a = 0; a < 8; ++a) {
                            const float h = hat(x + rx[a] * rr, z + rz[a] * rr);
                            lo = std::min(lo, h);
                            hi = std::max(hi, h);
                        }
                    }
                    by[q][static_cast<size_t>(bio[dom])].push_back(hi - lo);
                }
            }
        }
        std::printf("height range over a pad, %d seeds: share of land points whose pad "
                    "is under 0.5 / 1 / 2 m, and the median range (m)\n", nseeds);
        std::printf("%-10s %7s   %-28s %-28s %-28s\n", "biome", "points",
                    "pad radius 10 m", "pad radius 20 m", "pad radius 40 m");
        for (size_t b = 0; b < nb; ++b) {
            std::printf("%-10s %7zu", table[b].name.c_str(), by[0][b].size());
            for (int q = 0; q < 3; ++q) {
                std::vector<float>& v = by[q][b];
                if (v.empty()) { std::printf("   %-28s", "-"); continue; }
                std::sort(v.begin(), v.end());
                const double c = static_cast<double>(v.size());
                const double f05 = (std::lower_bound(v.begin(), v.end(), 0.5f) - v.begin()) / c;
                const double f1  = (std::lower_bound(v.begin(), v.end(), 1.0f) - v.begin()) / c;
                const double f2  = (std::lower_bound(v.begin(), v.end(), 2.0f) - v.begin()) / c;
                std::printf("   %5.1f%% %5.1f%% %5.1f%% med %4.1f",
                            100.0 * f05, 100.0 * f1, 100.0 * f2, v[v.size() / 2]);
            }
            std::printf("\n");
        }
        return 0;
    }

    if (tree_quantiles) {
        // The patch noise's distribution, which tree_cover_threshold in
        // field.h bakes. For cover c the threshold is the value the noise
        // exceeds with probability c. Sampled at the patch frequency over the
        // same seeds the gate uses, uniformly over the disc.
        std::vector<float> v;
        const int per = 20000;
        v.reserve(static_cast<size_t>(nseeds) * per);
        for (int s = 0; s < nseeds; ++s) {
            const uint64_t seed = 0x5EEDull * 1000003ull + static_cast<uint64_t>(s);
            const uint32_t sp = feature_seed(seed, FEATURE_TREE_PATCH);
            Rng rng(seed ^ 0x7EEull);
            for (int k = 0; k < per; ++k) {
                const float x = (rng.uniform() * 2.0f - 1.0f) * wp.radius;
                const float z = (rng.uniform() * 2.0f - 1.0f) * wp.radius;
                v.push_back(fbm(x * table.trees.patch_freq, z * table.trees.patch_freq, 3, 2.0f, 0.5f, sp));
            }
        }
        std::sort(v.begin(), v.end());
        std::printf("patch noise over %d seeds x %d samples: min %.4f max %.4f\n",
                    nseeds, per, v.front(), v.back());
        std::printf("cover -> threshold (P(n > q) = cover)\n");
        for (int c = 0; c <= 10; ++c) {
            const double p = 1.0 - c / 10.0;
            const size_t at = std::min(v.size() - 1, static_cast<size_t>(p * (v.size() - 1)));
            std::printf("  q[%d] = %+.4f\n", c, v[at]);
        }
        std::printf("check with the baked table:\n");
        for (int c = 1; c <= 9; ++c) {
            const float thr = tree_cover_threshold(c / 10.0f);
            const size_t above = v.end() - std::upper_bound(v.begin(), v.end(), thr);
            std::printf("  cover %.1f -> threshold %+.4f -> measured %.3f\n",
                        c / 10.0f, thr, double(above) / v.size());
        }
        return 0;
    }

    if (cave_access) {
        // Walk each land column down from above and find the first air below
        // the first solid. That depth is the thickness of the rind sealing
        // the cave system off from the surface.
        std::printf("cave access over %d seeds: depth of the first subsurface air\n", nseeds);
        int  cols = 0, with_air = 0;
        int  bucket[6] = {0, 0, 0, 0, 0, 0};   // <1, <2, <5, <10, <25, >=25 m
        float shallowest = 1.0e9f;
        for (int sd = 0; sd < nseeds; ++sd) {
            // Same seed derivation as the gate, so the two sets of numbers
            // describe the same 200 worlds.
            const SeedWorld cw = build_world(0x5EEDull * 1000003ull + static_cast<uint64_t>(sd), wp, table, ap);
            const float R = wp.radius;
            const int   N = 11;
            for (int gj = 0; gj < N; ++gj) {
                const float z = -R + (gj + 0.5f) * (2.0f * R / N);
                for (int gi = 0; gi < N; ++gi) {
                    const float x = -R + (gi + 0.5f) * (2.0f * R / N);
                    const float rr = std::sqrt(x * x + z * z) / R;
                    if (rr > 1.0f) continue;
                    const float surf = terrain_height(cw, wp, table, x, z, rr);
                    if (surf <= wp.sea_level) continue;

                    // First solid going down, then first air below it.
                    float first_solid = 1.0e9f;
                    float first_air = 1.0e9f;
                    for (int k = 0; k <= 900; ++k) {
                        const float y = surf + 60.0f - 1.0f * k;
                        const bool solid = terrain_density(cw, wp, table, x, y, z) > 0.0f;
                        if (solid && first_solid > 1.0e8f) first_solid = y;
                        if (!solid && first_solid < 1.0e8f) { first_air = y; break; }
                    }
                    if (first_solid > 1.0e8f) continue;
                    ++cols;
                    if (first_air > 1.0e8f) continue;
                    ++with_air;
                    const float depth = first_solid - first_air;
                    if (depth < shallowest) shallowest = depth;
                    if (depth < 1.0f) ++bucket[0];
                    else if (depth < 2.0f) ++bucket[1];
                    else if (depth < 5.0f) ++bucket[2];
                    else if (depth < 10.0f) ++bucket[3];
                    else if (depth < 25.0f) ++bucket[4];
                    else ++bucket[5];
                }
            }
        }
        std::printf("land columns sampled: %d, with subsurface air below them: %d (%.1f%%)\n",
                    cols, with_air, cols > 0 ? 100.0 * with_air / cols : 0.0);
        std::printf("shallowest rind anywhere: %.1f m\n", shallowest);
        std::printf("rind thickness  <1m %d   <2m %d   <5m %d   <10m %d   <25m %d   >=25m %d\n",
                    bucket[0], bucket[1], bucket[2], bucket[3], bucket[4], bucket[5]);
        std::printf("\nA rind that never reaches zero means no cave touches the surface:\n"
                    "the system is sealed and needs entrances designed in.\n");
        return 0;
    }

    if (section) {
        const int W = 1400, H = 300;
        std::printf("cross-section, seed %llu, %.0f m wide, %dx%d\n",
                    static_cast<unsigned long long>(section_seed), section_width, W, H);
        const SeedWorld sw = build_world(section_seed, wp, table, ap);
        std::vector<unsigned char> img(static_cast<size_t>(W) * H * 3, 0);
        render_section(sw, wp, table, 0.0f, section_width * 0.5f, -420.0f, 380.0f, img, W, H);
        if (!write_bmp(sheet_path, W, H, img)) {
            std::printf("FAILED to write %s\n", sheet_path);
            return 1;
        }
        std::printf("wrote %s\n", sheet_path);

        // What the cave field is actually doing, so a blank slice can be told
        // from a slice of solid rock.
        {
            double cmin = 1e30, cmax = -1e30, csum = 0.0;
            int n = 0, air = 0, below = 0;
            float smin = 1e30f, smax = -1e30f;
            for (int ix = 0; ix < 160; ++ix) {
                const float x = -section_width * 0.5f + section_width * (ix + 0.5f) / 160.0f;
                const float rr = std::sqrt(x * x) / wp.radius;
                if (rr > 1.0f) continue;
                const float surf = terrain_height(sw, wp, table, x, 0.0f, rr);
                if (surf < smin) smin = surf;
                if (surf > smax) smax = surf;
                for (int iy = 0; iy < 120; ++iy) {
                    const float y = surf - 400.0f * (iy + 0.5f) / 120.0f;   // below surface only
                    const float c = cave_field(x, y, 0.0f, wp.cave_freq, sw.s_cave, 0.0f);
                    if (c < cmin) cmin = c;
                    if (c > cmax) cmax = c;
                    csum += c;
                    ++n;
                    ++below;
                    if (terrain_density(sw, wp, table, x, y, 0.0f) <= 0.0f) ++air;
                }
            }
            std::printf("surface height %.0f..%.0f m\n", smin, smax);
            std::printf("cave_field over %d subsurface samples: min %.3f mean %.3f max %.3f\n",
                        n, cmin, n > 0 ? csum / n : 0.0, cmax);
            std::printf("subsurface samples that are air: %d of %d (%.2f%%)\n",
                        air, below, below > 0 ? 100.0 * air / below : 0.0);
        }
        return 0;
    }

    if (land_sweep) {
        // The band worth choosing from. 56 is roughly where we ship; the low
        // end is where quota granularity starts to bite.
        const float targets[] = {0.40f, 0.35f, 0.32f, 0.30f, 0.28f};
        std::printf("land fraction sweep, %d seeds per row, offset solved GLOBALLY for the mean\n",
                    nseeds);
        land_report_header();
        for (int i = 0; i < 5; ++i) land_report_row(targets[i], nseeds, wp, table, ap);
        std::printf("\nThe mean is the lever; the min column is where the islandness lives.\n");
        return 0;
    }

    if (land_target >= 0.0f) {
        std::printf("land fraction target %.1f%%, %d seeds, offset solved GLOBALLY for the mean\n",
                    100.0 * land_target, nseeds);
        land_report_header();
        land_report_row(land_target, nseeds, wp, table, ap);
        return 0;
    }

    if (components) {
        // Localises a cross-platform divergence to a layer. Each hash covers
        // one more stage than the last, so the first column that differs
        // between two platforms is where the determinism broke.
        {
            // Layer 4 is the first consumer of floats parsed out of
            // archetypes.json. If this differs, the divergence is in strtod,
            // not in the field function.
            uint64_t th = 0xCBF29CE484222325ull;
            for (size_t b = 0; b < table.size(); ++b) {
                const float f[12] = {
                    table[b].area_fraction, table[b].danger_band_min, table[b].danger_band_max,
                    table[b].danger_preferred, table[b].base_elevation, table[b].amplitude,
                    table[b].lacunarity, table[b].gain, table[b].ridge_blend,
                    table[b].flatness, table[b].overhang_strength, table[b].cave_density };
                for (int q = 0; q < 12; ++q) {
                    uint32_t bits;
                    std::memcpy(&bits, &f[q], 4);
                    th = fnv1a(th, bits);
                }
                th = fnv1a(th, table[b].octaves);
            }
            std::printf("archetype table hash: %016llx\n", static_cast<unsigned long long>(th));
        }
        std::printf("seed  layer0            layer1            fbm_shaped        cells             layer4base        layer5carved      segs\n");
        for (uint64_t ws = 0; ws < 8; ++ws) {
            WorldParams cw = wp;
            cw.grid = 1024;
            const SeedWorld cwld = build_world(ws, cw, table, ap);
            uint64_t h0 = 0xCBF29CE484222325ull, h1 = h0, h2 = h0, h3 = h0, hn = h0, hc = h0;
            const int HG = 256;
            const float CR = cw.radius, cs = 2.0f * CR / HG;
            for (int gj = 0; gj < HG; ++gj) {
                const float z = -CR + (gj + 0.5f) * cs;
                for (int gi = 0; gi < HG; ++gi) {
                    const float x = -CR + (gi + 0.5f) * cs;
                    const float rr = std::sqrt(x * x + z * z) / CR;
                    if (rr > 1.0f) continue;
                    const float a = layer0_height(x, z, rr, cwld.l0);
                    const float b = layer1_danger(x, z, rr, cw, cwld.s_dang);
                    // Split layer 4: the shaped noise alone (exercises abs and
                    // the ridge warp) versus the cell lookup alone (integers
                    // and sqrt only).
                    const float sn = fbm_shaped(x * cw.biome_freq, z * cw.biome_freq,
                                                5, 2.0f, 0.5f, 0.5f, cwld.s_height,
                                                1.0f / cw.biome_freq, 0.0f);
                    int li[4]; float ld[4];
                    const float wxx = x + cw.warp_amp * fbm(x * cw.warp_freq, z * cw.warp_freq, 2, 2.0f, 0.5f, cwld.s_wx);
                    const float wzz = z + cw.warp_amp * fbm(x * cw.warp_freq, z * cw.warp_freq, 2, 2.0f, 0.5f, cwld.s_wz);
                    const int lf = cwld.lookup.nearest4(cwld.pts, wxx, wzz, li, ld);
                    hn = fnv1a(hn, static_cast<uint64_t>(static_cast<int64_t>(sn * 65536.0f)));
                    for (int q = 0; q < lf; ++q) hc = fnv1a(hc, static_cast<uint64_t>(li[q] + 1));
                    const float c = terrain_base(cwld, cw, table, x, z, rr);
                    const float e = terrain_height(cwld, cw, table, x, z, rr);
                    h0 = fnv1a(h0, static_cast<uint64_t>(static_cast<int64_t>(a * 4096.0f)));
                    h1 = fnv1a(h1, static_cast<uint64_t>(static_cast<int64_t>(b * 4096.0f)));
                    h2 = fnv1a(h2, static_cast<uint64_t>(static_cast<int64_t>(c * 64.0f)));
                    h3 = fnv1a(h3, static_cast<uint64_t>(static_cast<int64_t>(e * 64.0f)));
                }
            }
            std::printf("%4llu  %016llx  %016llx  %016llx  %016llx  %016llx  %016llx  %d\n",
                        static_cast<unsigned long long>(ws),
                        static_cast<unsigned long long>(h0), static_cast<unsigned long long>(h1),
                        static_cast<unsigned long long>(hn), static_cast<unsigned long long>(hc),
                        static_cast<unsigned long long>(h2), static_cast<unsigned long long>(h3),
                        static_cast<int>(cwld.rivers.size()));
        }
        return 0;
    }

    if (closeup) {
        std::printf("close-up relief, seed %llu, %dpx\n",
                    static_cast<unsigned long long>(closeup_seed), tile);
        if (!single_relief(wp, table, ap, closeup_seed, sheet_path, tile)) {
            std::printf("FAILED to write %s\n", sheet_path);
            return 1;
        }
        std::printf("wrote %s\n", sheet_path);
        return 0;
    }

    if (dump) {
        // The CPU side of the ADR-001 tolerance check. Samples exactly as
        // tools/mapview's kernel does, so the two land fractions are directly
        // comparable. It cannot be a hash: WGSL 15.7.5 rules that out.
        const uint32_t s_cont = feature_seed(dump_world_seed, FEATURE_CONTINENT);
        const uint32_t s_dang = feature_seed(dump_world_seed, FEATURE_DANGER);
        Layer0Params dl0 = make_layer0(wp, dump_world_seed);
        if (wp.knee) { float a, b, c; apply_land_knee(dl0, wp, a, b, c); }
        const float R = wp.radius;
        const int   G = wp.grid;
        const float step = 2.0f * R / G;
        long long land = 0, disc = 0;
        for (int gj = 0; gj < G; ++gj) {
            const float z = -R + (gj + 0.5f) * step;
            for (int gi = 0; gi < G; ++gi) {
                const float x = -R + (gi + 0.5f) * step;
                const float rr = std::sqrt(x * x + z * z) / R;
                if (rr > 1.0f) continue;
                ++disc;
                if (layer0_height(x, z, rr, dl0) > wp.sea_level) ++land;
            }
        }
        std::printf("\nworld seed %llu, %d^2 grid, R = %.0f m\n",
                    static_cast<unsigned long long>(dump_world_seed), G, R);
        std::printf("  seed continent  0x%08x\n", s_cont);
        std::printf("  seed danger     0x%08x\n", s_dang);
        std::printf("  land fraction   %.2f%%  (%lld of %lld samples)\n",
                    disc > 0 ? 100.0 * static_cast<double>(land) / static_cast<double>(disc) : 0.0,
                    land, disc);
        return 0;
    }

    if (sheet) {
        std::printf("contact sheet: 64 seeds, %dpx tiles, w = %.2f, R = %.0fkm\n",
                    tile, wp.danger_w, wp.radius / 1000.0f);
        if (!contact_sheet(wp, table, ap, sheet_path, tile, relief)) {
            std::printf("FAILED to write %s\n", sheet_path);
            return 1;
        }
        std::printf("wrote %s\n", sheet_path);
        return 0;
    }

    if (adjacency) {
        test_adjacency(nseeds, wp, table, ap, 1.0f, true);
        test_adjacency(nseeds, wp, table, ap, 2.0f, false);
        test_adjacency(nseeds, wp, table, ap, 3.0f, false);
        return 0;
    }

    if (sweep_w) {
        // If the contiguity bonus is not what clumps cells into patches, the
        // danger field's own spatial correlation must be. Sweep w and the
        // danger feature size and watch patch size and radial ordering.
        const float ws[]    = {0.05f, 0.10f, 0.20f, 0.35f};
        const float feats[] = {2500.0f, 4500.0f, 8000.0f};
        print_header();
        for (size_t fi = 0; fi < 3; ++fi) {
            for (size_t wi = 0; wi < 4; ++wi) {
                WorldParams w2 = wp;
                w2.danger_w    = ws[wi];
                w2.danger_freq = 1.0f / feats[fi];
                AssignParams a2 = ap;
                a2.quota_mode = QUOTA_HALF_CELL;
                char label[64];
                std::snprintf(label, sizeof(label), "w=%.2f feat=%.1fkm", ws[wi], feats[fi] / 1000.0f);
                print_summary(label, run(nseeds, w2, table, a2));
            }
        }
        return 0;
    }

    if (sweep_bands) {
        // The candidate set is ~1 because quota exhaustion closes biomes out.
        // Widening the danger bands gives the cost function something to
        // choose between -- does the contiguity bonus come back to life, and
        // what does the wider band cost in radial ordering?
        const float scales[] = {1.0f, 1.5f, 2.0f, 3.0f};
        const float contig[] = {0.0f, 0.4f};
        print_header();
        for (size_t ci = 0; ci < 2; ++ci) {
            for (size_t si = 0; si < 4; ++si) {
                ArchetypeTable t2 = table;
                for (size_t b = 0; b < t2.biomes.size(); ++b) {
                    BiomeArchetype& a = t2.biomes[b];
                    const float lo = a.danger_preferred - (a.danger_preferred - a.danger_band_min) * scales[si];
                    const float hi = a.danger_preferred + (a.danger_band_max - a.danger_preferred) * scales[si];
                    a.danger_band_min = std::max(0.0f, lo);
                    a.danger_band_max = std::min(1.0f, hi);
                }
                AssignParams a2 = ap;
                a2.quota_mode = QUOTA_HALF_CELL;
                a2.contiguity_bonus = contig[ci];
                char label[64];
                std::snprintf(label, sizeof(label), "band x%.1f contig=%.1f", scales[si], contig[ci]);
                print_summary(label, run(nseeds, wp, t2, a2));
            }
        }
        return 0;
    }

    if (sweep_cells) {
        // At R = 10 km, how small do cells have to get before the +/-10%
        // quota gate passes -- and what does that cost in patch size?
        const float areas[] = {1.28e6f, 0.90e6f, 0.64e6f, 0.45e6f, 0.32e6f};
        const int   modes[] = {QUOTA_DOC, QUOTA_HALF_CELL};
        const char* names[] = {"doc", "half-cell"};
        print_header();
        for (size_t mi = 0; mi < 2; ++mi) {
            for (size_t ai = 0; ai < 5; ++ai) {
                WorldParams  w2 = wp; w2.cell_area_target = areas[ai];
                AssignParams a2 = ap; a2.quota_mode = modes[mi];
                char label[64];
                std::snprintf(label, sizeof(label), "%s cell=%.2fkm2", names[mi], areas[ai] / 1.0e6f);
                print_summary(label, run(nseeds, w2, table, a2));
            }
        }
        return 0;
    }

    if (detail) {
        print_detail(wp, table, ap, 0x5EEDull * 1000003ull);
        return 0;
    }

    if (!sweep) {
        std::printf("R = %.0f m, %d seeds, %d^2 grid, w = %.2f, danger feature = %.1f km, "
                    "repair = %d passes\n",
                    wp.radius, nseeds, wp.grid, wp.danger_w,
                    0.001f / wp.danger_freq, ap.repair_passes);
        print_header();
        char label[64];
        std::snprintf(label, sizeof(label), "R=%.0fkm", wp.radius / 1000.0f);
        // Throughput, measured BEFORE the 200-seed run and as the best of
        // three. Taken afterwards it contended with threads that had just
        // finished and swung by more than 2x between runs, which is useless as
        // a regression guard -- the fix is a better measurement, not a looser
        // threshold.
        double ns = 1.0e30;
        {
            const int N = 1000000;
            const Layer0Params sd = make_layer0(wp, 0);
            for (int rep = 0; rep < 3; ++rep) {
                double sink = 0.0;
                const std::chrono::high_resolution_clock::time_point t0 =
                    std::chrono::high_resolution_clock::now();
                for (int i = 0; i < N; ++i) {
                    const float x = static_cast<float>(i & 2047) * 9.7f - 10000.0f;
                    const float z = static_cast<float>(i >> 11) * 9.7f - 10000.0f;
                    sink += layer0_height(x, z, 0.5f, sd);
                }
                const std::chrono::high_resolution_clock::time_point t1 =
                    std::chrono::high_resolution_clock::now();
                const double e = std::chrono::duration<double, std::nano>(t1 - t0).count() / N;
                if (e < ns) ns = e;
                if (sink == 1234.5678) std::printf("");   // keep the loop
            }
        }

        const Summary s = run(nseeds, wp, table, ap);
        print_summary(label, s);

        // Golden seeds.
        Golden g;
        const bool had_golden = load_golden(g);
        // --bless and --golden returned long before this point, so all that is
        // left here is reporting. The comparison itself is the gate's, not a
        // second copy: two implementations would eventually disagree, and the
        // one that disagreed quietly would be this one.
        std::vector<std::pair<uint64_t, uint64_t> > golden_now;
        golden_hashes(wp, table, ap, golden_now);
        const int  golden_moved = had_golden ? golden_moved_count(g, golden_now) : 0;
        const bool golden_ok = had_golden && golden_moved == 0 &&
                               g.generator_version == kGeneratorVersion;

        std::printf("\nchecks over %d seeds\n", nseeds);
        char d[8192];
        // ADR-015's two new verdicts, computed here so the conjunction at the
        // bottom can see them. The file already records what happens when it
        // cannot: "It printed FAIL and never failed the run."
        const bool wall_ok = !table.wall.present || s.wall_failures == 0;
        const bool spawn_crit_ok = !table.spawn.present ||
            ((s.seeds > 0 && double(s.spawn_strict_n) / s.seeds >= 0.95) &&
             s.spawn_relaxed_out_n == 0);

        std::snprintf(d, sizeof(d), "%d seeds missing a biome", s.presence_failures);
        line("presence", s.presence_failures == 0, d);
        std::snprintf(d, sizeof(d), "max %.1f%% off target, tolerance 10%% (worst: %s, %+.1f%%)",
                      100.0 * s.max_quota_err,
                      s.worst_quota_biome >= 0 ? table[s.worst_quota_biome].name.c_str() : "-",
                      100.0 * s.worst_quota_signed);
        line("quota", s.quota_failures == 0, d);
        std::snprintf(d, sizeof(d), "Spearman %s %.2f, threshold %s0.80 (danger runs %s)",
                      wp.danger_invert ? "max" : "min",
                      wp.danger_invert ? s.max_spearman : s.min_spearman,
                      wp.danger_invert ? "-" : "", wp.danger_invert ? "INWARD" : "outward");
        line("radial order", s.radial_failures == 0, d);
        // A mean target plus a per-seed band, not a tight per-seed target.
        // The spread IS the islandness, so squeezing every seed onto the
        // mean would remove the archipelagos along with it.
        const bool land_mean_ok = std::fabs(s.mean_land_frac - kLandMeanTarget) <= 0.02f;
        std::snprintf(d, sizeof(d), "mean %.1f%% (target %.1f +/- 2), seeds %.1f-%.1f%% "
                      "(band %.0f-45), %d outside",
                      100.0 * s.mean_land_frac, 100.0 * kLandMeanTarget,
                      100.0 * s.min_land_frac, 100.0 * s.max_land_frac,
                      100.0 * kLandSeedMin, s.land_failures);
        line("land fraction", s.land_failures == 0 && land_mean_ok, d);
        std::snprintf(d, sizeof(d), "%d seeds break an authored adjacency rule", s.adjacency_failures);
        line("adjacency", s.adjacency_failures == 0, d);
        std::snprintf(d, sizeof(d), "%d seeds with land past r=0.95 or a rim above the void",
                      s.taper_failures);
        line("edge taper", s.taper_failures == 0, d);
        std::snprintf(d, sizeof(d), "smallest spawn landmass %d cells; %d seeds under %d "
                      "(a reading since v18: a bare islet is an allowed start)",
                      s.min_home_cells, s.home_failures, kHomeMinCells);
        std::printf("  %-18s %-6s %s\n", "home landmass", "n/a", d);
        std::snprintf(d, sizeof(d), "within 2 km of the spawn the calmest biome holds %.0f%% of the land, tiers 3 and up %.1f%%; %d of %d seeds have some of those",
                      s.start_land > 0.0 ? 100.0 * s.start_calm / s.start_land : 0.0,
                      s.start_land > 0.0 ? 100.0 * s.start_far / s.start_land : 0.0, s.start_far_seeds, nseeds);
        std::printf("  %-18s %-6s %s\n", "start mix", "n/a", d);
        std::snprintf(d, sizeof(d), "%d seeds with a biome unreachable by sea", s.boat_failures);
        line("boat connect", s.boat_failures == 0, d);
        // ADR-015 decision 3. Closure is the acceptance test, and the profile
        // makes it true by construction (the crest is lifted to clear both
        // the local ground and sea level), so this verifies the
        // implementation. The tier rule is the other half: no outside-tier
        // land cell may be inside the ring, on any seed.
        if (table.wall.present) {
            std::snprintf(d, sizeof(d), "%d gaps and %d start-tier cells inside, over %d seeds; "
                          "crest clears the ground by %.1f m at worst and the sea by %.1f m",
                          s.wall_gaps, s.wall_tier_breaks, s.seeds, s.min_wall_rise, s.min_wall_abs);
            line("wall closed", wall_ok, d);
            // v29's 3D face cuts gullies into the skirt, and this check cannot
            // see them: it samples terrain_height ON THE CENTRE LINE. What
            // keeps the ring closed there is arithmetic rather than sampling
            // -- the cut leaves `keep` of the distance to the foot, so the
            // shape is still 1 wherever keep * (half_width - d) >= taper *
            // half_width -- and the loader refuses keep <= taper, which is
            // exactly the condition for that band to exist. Printed, because
            // a guarantee nobody can read is one nobody checks.
            if (table.wall.face_relief_m > 0.0f || table.wall.strata_m > 0.0f) {
                const float hw = 0.5f * table.wall.width_m;
                // v29: the carve is weighted to zero across the plateau and
                // crosses over the rim, so what keeps the full crest at every
                // height is the plateau inside that crossing -- not the
                // keep/taper ratio the height-domain version relied on.
                const float band = 2.0f * ((1.0f - table.wall.taper) * hw - kFaceRim);
                std::snprintf(d, sizeof(d), "relief %.0f m + strata %.0f m cut into the skirt, keeping %.2f of "
                              "the lift (taper %.2f): a band %.0f m wide keeps the FULL crest at every height; "
                              "LOD agreement ON THE FACE %.2f of a voxel (limit 1.00) over %d probes",
                              table.wall.face_relief_m, table.wall.strata_m, table.wall.face_keep,
                              table.wall.taper, band, s.face_lod_worst, s.face_probes);
                line("wall face", band > 0.0f && s.face_lod_worst <= 1.0f && s.face_probes > 0, d);
            }
            if (table.wall.talus_rise_m > 0.0f) {
                // THE GRADIENT IS THE CHECK. An apron the character cannot
                // walk up is a second wall in front of the first, which is the
                // one thing it must not be; and one that CLIMBS outward is a
                // trench against the cliff rather than a ramp to it. The rise
                // is a reading: it is the apron's own height, terrain_height
                // less the same height with the ring not applied.
                const float foot = table.wall.talus_rise_m * (1.0f + table.wall.talus_curve)
                                 / table.wall.talus_run_m;
                const float toe  = table.wall.talus_rise_m * (1.0f - table.wall.talus_curve)
                                 / table.wall.talus_run_m;
                std::snprintf(d, sizeof(d), "%.0f m over %.0f m, curve %.2f: the profile's own "
                              "gradients are %.2f at the foot and %.2f at the toe; measured on the "
                              "ground it stands %.1f m at worst, ADDS no gradient over %.2f "
                              "(limit %.2f, the character's climb), never climbs outward by more "
                              "than %.3f m in half a metre, and LOD agreement on it is %.2f of a "
                              "voxel over %d probes",
                              table.wall.talus_rise_m, table.wall.talus_run_m, table.wall.talus_curve,
                              foot, toe, s.talus_rise_max, s.talus_grade_max, kTalusMaxSlope,
                              s.talus_bump_max, s.talus_lod_worst, s.talus_probes);
                // The outward climb is a READING, not a bound: a cone that
                // grows along the ring must rise a little away from the cliff
                // where it is growing, and that is the coalescing the
                // modulation exists for. The GRADIENT is the assertion.
                line("wall talus", s.talus_probes > 0 && s.talus_grade_max <= kTalusMaxSlope &&
                                   s.talus_lod_worst <= 1.0f, d);
            }
            // The pocket: what the allowance in r_wall is actually spent on.
            // A reading with a stated target rather than an assertion -- the
            // ADR calls 10-20% the aim and `pocket` is the lever, and which
            // end of it a world wants is a feel call like w was.
            std::snprintf(d, sizeof(d), "r_wall %.3f (%.3f-%.3f), %.1f%% of land outside it "
                          "(wanted %.1f%%); of that, %.1f%% is not a start tier "
                          "(%.1f-%.1f, target 10-20)",
                          s.mean_r_wall, s.min_r_wall, s.max_r_wall,
                          100.0 * s.mean_wall_outside, 100.0 * s.wall_target,
                          100.0 * s.mean_wall_pocket, 100.0 * s.min_wall_pocket,
                          100.0 * s.max_wall_pocket);
            std::printf("  %-18s %-6s %s\n", "wall", "n/a", d);
        }
        {
            bool geom = false;
            for (size_t b = 0; b < table.size(); ++b) if (table[b].centre_radius > 0.0f) geom = true;
            if (geom) {
                std::snprintf(d, sizeof(d), "the centre takes %.1f%% of land (min %.1f%%); placed by "
                              "geometry, so it has no quota and its land is out of the others'",
                              100.0 * s.mean_centre_share, 100.0 * s.min_centre_share);
                std::printf("  %-18s %-6s %s\n", "olympus", "n/a", d);
            }
        }
        // Measured, never asserted. Whether a world should read as one
        // continent or as an archipelago is a design decision taken by eye on
        // the contact sheet, exactly as w was -- see README section 8.
        std::snprintf(d, sizeof(d), "%.1f landmasses/seed (max %d), spawn landmass holds "
                      "%.1f%% of land (min %.1f%%)",
                      s.mean_landmasses, s.max_landmasses,
                      100.0 * s.mean_home_share, 100.0 * s.min_home_share);
        std::printf("  %-18s %-6s %s\n", "islandness", "n/a", d);
        if (s.mt_seeds > 0) {
            const double inv = 1.0 / s.mt_seeds;
            std::snprintf(d, sizeof(d), "%.1f massifs/seed (%.1f with satellites); %d seeds short of boss "
                          "candidates, %d with one under %.0f m (smallest %.0f m); prominence %.0f-%.0f m; LOD %.2f "
                          "of a voxel over the massifs; the mountain row %.1f%% of land, %.0f%% of it over 50 degrees",
                          s.mt_parents * inv, s.mt_count * inv, s.mt_short, s.mt_low,
                          static_cast<double>(table.mountains.outer_min_m), static_cast<double>(s.mt_cand_min),
                          static_cast<double>(s.mt_prom_lo), static_cast<double>(s.mt_prom_hi),
                          static_cast<double>(s.mt_lod), 100.0 * s.mt_share * inv, 100.0 * s.mt_cliff * inv);
            std::printf("  %-18s %-6s %s\n", "mountains", s.mt_failures == 0 ? "PASS" : "FAIL", d);
            std::snprintf(d, sizeof(d), "massifs within 5 km of the start -> seeds: 0:%d 1:%d 2:%d 3:%d 4+:%d; "
                          "true summit by index %d/%d/%d, by quadrant %d/%d/%d/%d",
                          s.mt_near_hist[0], s.mt_near_hist[1], s.mt_near_hist[2], s.mt_near_hist[3], s.mt_near_hist[4],
                          s.mt_true_idx[0], s.mt_true_idx[1], s.mt_true_idx[2],
                          s.mt_true_quad[0], s.mt_true_quad[1], s.mt_true_quad[2], s.mt_true_quad[3]);
            std::printf("  %-18s %-6s %s\n", "", "", d);
        }
        {
            // ADR-021 phase 2: the same by ring, centre outward. Land is the
            // share of cells that are mostly land; mass is the size of the
            // landmass the average land cell there is on, as % of all land.
            std::string a = "by ring, land:", b = "landmass a land cell is on:";
            for (int k = 0; k < 5; ++k) {
                char t[32];
                std::snprintf(t, sizeof(t), " %4.1f%%", s.ring_cells[k] > 0 ? 100.0 * s.ring_land[k] / s.ring_cells[k] : 0.0);
                a += t;
                std::snprintf(t, sizeof(t), " %4.1f%%", s.ring_land[k] > 0 ? 100.0 * s.ring_mass[k] / s.ring_land[k] : 0.0);
                b += t;
            }
            std::printf("  %-18s %-6s %s;  %s\n", "", "", a.c_str(), b.c_str());
        }
        // Layer 0 prototype readings (docs/worldgen-design.md, "Layer 0,
        // proposed"), on the same terms: measured, never asserted.
        std::snprintf(d, sizeof(d), "on foot from spawn %.1f%% of land (min %.1f%%, max %.1f%%), "
                      "every biome on foot on %d of %d seeds",
                      100.0 * s.mean_reach, 100.0 * s.min_reach, 100.0 * s.max_reach,
                      s.reach_all_biomes, s.seeds);
        std::printf("  %-18s %-6s %s\n", "", "", d);
        {
            std::string hist = "biomes on foot -> seeds:";
            for (int b = 0; b < 16; ++b) {
                if (!s.reach_biome_hist[b]) continue;
                char t[32];
                std::snprintf(t, sizeof(t), "  %d:%d", b, s.reach_biome_hist[b]);
                hist += t;
            }
            std::printf("  %-18s %-6s %s\n", "", "", hist.c_str());
        }
        std::snprintf(d, sizeof(d), "shelf (water < 0.85 m) %.1f km2/seed (max %.1f)",
                      s.mean_shelf_km2, s.max_shelf_km2);
        std::printf("  %-18s %-6s %s\n", "", "", d);
        std::snprintf(d, sizeof(d), "land before knee %.1f%% (max %.1f%%), after %.1f%% (max %.1f%%)%s, "
                      "knee %.1f ms (max %.1f)",
                      100.0 * s.mean_raw_land, 100.0 * s.max_raw_land,
                      100.0 * s.mean_knee_land, 100.0 * s.max_knee_land,
                      wp.knee ? "" : " [knee off]", s.mean_knee_ms, s.max_knee_ms);
        std::printf("  %-18s %-6s %s\n", "", "", d);
        std::snprintf(d, sizeof(d), "regime size %.0f-%.0f m, mean %+.3f..%+.3f, amp %.3f-%.3f%s",
                      s.min_rsize, s.max_rsize, s.min_rmean, s.max_rmean, s.min_ramp, s.max_ramp,
                      wp.regime_draw ? " (drawn per seed)" : " (fixed)");
        std::printf("  %-18s %-6s %s\n", "", "", d);
        // ADR-015 decision 4's own bar: at least 95% meet every criterion
        // strictly, and no seed reaches the last fallback.
        if (table.spawn.present) {
            const double strict_share = s.seeds > 0 ? double(s.spawn_strict_n) / s.seeds : 0.0;
            std::string hist;
            for (int k = 0; k < 8; ++k) {
                if (!s.spawn_relax_hist[k]) continue;
                char t[32];
                std::snprintf(t, sizeof t, "  %d:%d", k, s.spawn_relax_hist[k]);
                hist += t;
            }
            std::snprintf(d, sizeof(d), "%d of %d meet every criterion strictly (%.1f%%, bar 95%%), "
                          "%d past the last rung (bar 0); relax used ->%s; mean %.0f m from the centre",
                          s.spawn_strict_n, s.seeds, 100.0 * strict_share,
                          s.spawn_relaxed_out_n, hist.c_str(), s.mean_spawn_dist);
            line("spawn criteria", spawn_crit_ok, d);
            {
                std::string bind;
                for (int k = 0; k < 8 && k < int(table.spawn.require.size()); ++k) {
                    if (!s.spawn_bind[k]) continue;
                    char t[64];
                    std::snprintf(t, sizeof t, "  %s:%d", table.spawn.require[k].what.c_str(),
                                  s.spawn_bind[k]);
                    bind += t;
                }
                std::snprintf(d, sizeof(d), "the criterion that bound most often, per seed:%s",
                              bind.empty() ? "  none" : bind.c_str());
                std::printf("  %-18s %-6s %s\n", "", "", d);
            }
        }
        std::snprintf(d, sizeof(d), "%d seeds without a coastal spawn in the calmest biome",
                      s.spawn_failures);
        line("spawn", s.spawn_failures == 0, d);
        // The design doc's 20 ns/sample is a serial-equivalent budget for the
        // complete field function on the shipping path. This is a scalar CPU
        // reference build of layers 0-1 only, so it cannot be judged against
        // that number yet. Gated as a regression guard, and tracked so cost
        // creep is visible before it hurts.
        std::snprintf(d, sizeof(d), "worst seed has %.1f%% of land under 30 degrees, threshold 60%%",
                      100.0 * s.min_slope_gentle);
        line("slope budget", s.slope_failures == 0, d);
        std::snprintf(d, sizeof(d), "%.2f%% of subsurface is cave air, %.1f%% of land columns "
                      "overhang", 100.0 * s.mean_cave_fraction, 100.0 * s.mean_overhang_cols);
        std::printf("  %-18s %-6s %s\n", "volumetrics", "n/a", d);
        std::snprintf(d, sizeof(d), "worst LOD differs from LOD 0 by %.2f of its voxel "
                      "(limit 1.00)", s.max_lod_worst);
        line("LOD agreement", s.lod_failures == 0, d);
        std::snprintf(d, sizeof(d), "%d seeds step over 5 cm where the cell blend changes hands; "
                      "worst %.3f m base, %.3f m 3D, %ld crossings",
                      s.seam_failures, s.max_seam_h, s.max_seam_t, s.seam_crossings);
        line("blend seams", s.seam_failures == 0, d);
        std::snprintf(d, sizeof(d), "%d seeds have dry land with no land cell in reach; "
                      "%ld of %ld samples, worst seed %.2f%%",
                      s.cover_failures, s.cover_bare, s.cover_dry, 100.0 * s.max_cover_bare);
        line("land coverage", s.cover_failures == 0, d);
        if (s.river_failures == 0)
            std::snprintf(d, sizeof(d), "%.0f segments/seed, all descending and reaching the sea "
                          "(%d seeds with no valley)", s.mean_river_segments, s.river_none);
        else
            std::snprintf(d, sizeof(d), "%.0f segments/seed; %d seeds with none, %d with one climbing, "
                          "%d with one not reaching the sea", s.mean_river_segments, s.river_none,
                          s.river_climb, s.river_stranded);
        line("river sanity", s.river_failures == 0, d);
        {
            std::string per;
            for (size_t b = 0; b < table.size() && b < s.tree_per_ha.size(); ++b) {
                char one[64];
                std::snprintf(one, sizeof(one), "%s%s %.0f", b ? ", " : "",
                              table[b].name.c_str(), s.tree_per_ha[b]);
                per += one;
            }
            std::snprintf(d, sizeof(d), "trees/ha %s; rank vs configured %.2f (min 0.80), "
                          "%d bare seed-biomes, %.0f trees hashed/seed",
                          per.c_str(), s.tree_spearman, s.tree_bare_seeds, s.mean_golden_trees);
            line("trees", s.tree_failures == 0, d);
        }
        if (table.rocks.present) {
            // One clause per KIND, naming only the biomes it actually grows
            // in: eleven kinds across ten biomes is a hundred numbers, and
            // the ones worth reading are the ones that are not zero.
            std::string per;
            for (size_t kind = 0; kind < s.rock_per_ha.size() && kind < table.rocks.kinds.size(); ++kind) {
                std::string one;
                for (size_t b = 0; b < table.size() && b < s.rock_per_ha[kind].size(); ++b) {
                    if (s.rock_per_ha[kind][b] <= 0.0) continue;
                    char q[80];
                    std::snprintf(q, sizeof(q), "%s%s %.3g", one.empty() ? "" : " ", table[b].name.c_str(),
                                  s.rock_per_ha[kind][b]);
                    one += q;
                }
                if (one.empty()) one = "nowhere";
                per += (per.empty() ? "" : "; ") + table.rocks.kinds[kind].name + " " + one;
            }
            char thin[112] = "";
            if (s.rock_thin > 0)
                std::snprintf(thin, sizeof(thin), "; %d trace(s) over the bar but inside their own sampling error",
                              s.rock_thin);
            std::snprintf(d, sizeof(d), "per ha: %s; %d unseated, %.0f rocks hashed/seed%s",
                          per.c_str(), s.rocks_unseated, s.mean_golden_rocks, thin);
            line("rocks", s.rock_failures == 0, d);
        }
        if (table.forage.present) {
            std::string per;
            for (size_t b = 0; b < table.size() && b < s.forage_per_km2.size(); ++b) {
                if (s.forage_per_km2[b] < 0.05) continue;
                char one[80];
                std::snprintf(one, sizeof(one), "%s%s %.0f", per.empty() ? "" : ", ", table[b].name.c_str(),
                              s.forage_per_km2[b]);
                per += one;
            }
            std::snprintf(d, sizeof(d), "patches/km2 %s; %.2f plants a patch; %d unseated, %.0f plants hashed/seed",
                          per.empty() ? "none" : per.c_str(), s.forage_plants_per_patch, s.forage_unseated,
                          s.mean_golden_forage);
            line("forage", s.forage_failures == 0, d);
        }
        if (table.flats.present) {
            std::string per;
            for (size_t b = 0; b < s.flat_per_seed.size(); ++b) {
                if (s.flat_per_seed[b] < 0.05 && table[b].flat_chance <= 0.0f) continue;
                char one[64];
                std::snprintf(one, sizeof(one), "%s%s %.1f", per.empty() ? "" : ", ",
                              table[b].name.c_str(), s.flat_per_seed[b]);
                per += one;
            }
            std::snprintf(d, sizeof(d), "%.1f sites/seed (%s), mean radius %.0f m; worst pad range "
                          "%.3f m (limit 0.02), steepest shoulder %.2f rise/run (limit 0.6), "
                          "and %.2f m of relief over the same pad in 3D, where layer 6 lumps on top",
                          s.mean_flats, per.c_str(), s.flat_mean_radius, s.flat_worst_pad, s.flat_worst_rim,
                          s.flat_worst_3d);
            line("flat sites", s.flat_failures == 0, d);
        }
        if (table.sites.present) {
            // Every anchored kind is counted per seed, so the denominator is
            // seeds x anchored kinds: it read "184 of 200" the day a second
            // anchored kind arrived, which was the shrine's count with the
            // tablet's misses mixed in.
            int anchored = 0;
            for (const worldgen::SiteKind& k : table.sites.kinds) if (k.anchor_spawn) ++anchored;
            const int anchored_pairs = nseeds * (anchored > 0 ? anchored : 1);
            // One clause per kind: how many a seed, how many of them are on
            // the SPAWN'S OWN landmass, and the nearest on foot. The last two
            // are readings and not bars -- decision 6 places by biome and
            // never by landmass, and `spread` pushes a kind's sites apart,
            // which over 32 landmasses a seed means pushing them onto
            // different islands. A tier whose sites are never walkable is a
            // progression stall, and it should be legible here rather than
            // found in phase 6.
            std::string per;
            for (size_t k = 0; k < s.site_per_seed.size() && k < table.sites.kinds.size(); ++k) {
                char q[192];
                const float nf = s.site_foot_seeds[k] > 0 ? s.site_foot_near[k] : -1.0f;
                std::snprintf(q, sizeof(q), "%s%s %.1f/%.1f home", per.empty() ? "" : ", ",
                              table.sites.kinds[k].name.c_str(),
                              s.site_per_seed[k], s.site_home_per_seed[k]);
                per += q;
                if (nf >= 0.0f) {
                    std::snprintf(q, sizeof(q), " (nearest on foot %.1f km on %d/%d seeds)",
                                  nf / 1000.0f, s.site_foot_seeds[k], nseeds);
                    per += q;
                }
                // An anchored kind: how far from the spawn its nearest stood,
                // min / median / max over the seeds, and how many in range.
                if (k < s.site_anchor_ds.size() && !s.site_anchor_ds[k].empty()) {
                    std::vector<float> ds = s.site_anchor_ds[k];
                    std::sort(ds.begin(), ds.end());
                    const worldgen::SiteKind& sk = table.sites.kinds[k];
                    int in = 0;
                    for (float d0 : ds) in += (d0 >= sk.anchor_min_m - 1.0f && d0 <= sk.anchor_max_m) ? 1 : 0;
                    std::snprintf(q, sizeof(q), " {from the spawn %.0f/%.0f/%.0f m, in %.0f-%.0f on %d/%zu}",
                                  ds.front(), ds[ds.size() / 2], ds.back(), sk.anchor_min_m, sk.anchor_max_m, in,
                                  ds.size());
                    per += q;
                }
                if (s.site_relaxed[k] > 0.0) {
                    std::snprintf(q, sizeof(q), " [relaxed on %.0f]", s.site_relaxed[k]);
                    per += q;
                }
                if (s.site_short[k]) {
                    std::snprintf(q, sizeof(q), " SHORT ON %d SEEDS", s.site_short[k]);
                    per += q;
                }
            }
            std::snprintf(d, sizeof(d),
                          "%.0f sites/seed: %s; overlaps %d%s, flat-site %d, "
                          "spread %d (measured only where no rung was used), dry-floor-wet %d, "
                          "drowned-floor-dry %d, ore outside its site %d; ANCHORED sites (every kind "
                          "with an anchor: the shrine, and since v31 the oracle tablet) within their anchor on "
                          "%d of %d, on the spawn's landmass on %d (worst %.0f m; each bounded at twice its own "
                          "anchor, the first's %.0f); pad level "
                          "to %.3f m, and %.2f m in 3D "
                          "(lip: %ld of %ld rim points below the floor, worst %.2f m) "
                          "through terrain_density, which layer 6 lumps on top",
                          s.mean_sites, per.c_str(), s.site_overlaps,
                          s.site_overlap_pair.empty() ? "" : (" (" + s.site_overlap_pair + ")").c_str(),
                          s.site_flat_fails, s.site_spread_fails, s.site_wet_fails,
                          s.site_drowned_fails, s.site_ore_fails,
                          anchored_pairs - s.site_shrine_far, anchored_pairs, anchored_pairs - s.site_shrine_offshore,
                          s.site_shrine_max,
                          2.0f * (table.sites.kinds.empty() ? 0.0f : table.sites.kinds[0].anchor_max_m),
                          s.site_worst_pad, s.site_worst_3d,
                          s.site_lip_n, s.site_lip_of, s.site_lip_m);
            line("sites", s.site_failures == 0, d);
        }
        if (s.placed_caves) {
            // The guarantee: of the cells whose centre stands on a biome's
            // dry land, at least 90% hold a cave, for every biome with caves.
            std::string per;
            int under = 0;
            for (size_t b = 0; b < s.cave_cells.size(); ++b) {
                if (table[b].cave_per_km2 <= 0.0f) continue;
                const double share = s.cave_cells[b] > 0 ? double(s.cave_filled[b]) / s.cave_cells[b] : 0.0;
                const double dens = s.cave_cells[b] > 0 ? table[b].cave_per_km2 * double(s.cave_count[b]) / s.cave_cells[b] : 0.0;
                if (dens < 0.9 * table[b].cave_per_km2) ++under;
                char t[160];
                std::snprintf(t, sizeof(t), " %s %.2f/km2 of %.1f (cells filled %.0f%%)", table[b].name.c_str(),
                              dens, table[b].cave_per_km2, 100.0 * share);
                per += t;
            }
            std::snprintf(d, sizeof(d), "placed: %.1f caves/seed; density%s (floor 90%% of per_km2); "
                          "%.0f m mean depth; %d mouths sealed, %d caves blocked on the way in, %d breached",
                          double(s.caves_built) / std::max(1, s.seeds), per.c_str(), s.mean_entrance_reach,
                          s.entrance_mouths_sealed, s.entrance_segs_pinched, s.caves_breached);
        } else if (caves_enabled(table)) {
            std::snprintf(d, sizeof(d), "%.1f shafts/seed (min %d, floor 8), reaching cave air "
                          "%.0f m down; %d mouths sealed, %d sampled segments still solid",
                          s.mean_entrance_trunks, s.min_entrance_trunks, s.mean_entrance_reach,
                          s.entrance_mouths_sealed, s.entrance_segs_pinched);
        } else {
            std::snprintf(d, sizeof(d), "caves OFF (every cave_density 0): %d seeds built a "
                          "shaft, must be 0", s.entrance_failures);
        }
        line("cave entrances", s.entrance_failures == 0, d);
        std::snprintf(d, sizeof(d), "%.0f ns/sample, scalar CPU reference; design budget is "
                      "20 ns serial-equivalent for the full field on the shipping path", ns);
        // 1600 since v18 (400 before): the regime and the fine continent noise
        // are two more fbm stacks per sample. Measured 189 -> 441 ns on the
        // dev machine but 207 -> 787 on CI's Windows runner (98 -> 418 on
        // Linux), so the guard keeps v17's ~2x over CI's Windows figure.
        line("throughput", ns <= 1600.0, d);
        if (!had_golden) {
            std::snprintf(d, sizeof(d), "no %s -- run with --bless to pin this world",
                          kGoldenPath);
        } else if (golden_moved > 0) {
            std::snprintf(d, sizeof(d), "%d of %d moved: revert, or bump kGeneratorVersion",
                          golden_moved, static_cast<int>(g.seeds.size()));
        } else if (g.generator_version != kGeneratorVersion) {
            std::snprintf(d, sizeof(d),
                          "hashes agree but are pinned at %d, not %d -- run --bless",
                          g.generator_version, kGeneratorVersion);
        } else {
            std::snprintf(d, sizeof(d), "%d seeds pinned at generator_version %d",
                          static_cast<int>(g.seeds.size()), g.generator_version);
        }
        line("golden seeds", golden_ok, d);

        // Automated checks cannot tell you whether a world is interesting.
        const bool sheet_ok = contact_sheet(wp, table, ap, sheet_path, tile);
        std::snprintf(d, sizeof(d), "%s", sheet_ok ? sheet_path : "could not write");
        line("contact sheet", sheet_ok, d);

        const bool all = s.presence_failures == 0 && s.quota_failures == 0 &&
                         s.radial_failures == 0 && s.land_failures == 0 &&
                         s.adjacency_failures == 0 && s.taper_failures == 0 &&
                         s.boat_failures == 0 &&
                         s.spawn_failures == 0 && s.slope_failures == 0 &&
                         land_mean_ok &&
                         s.river_failures == 0 && s.lod_failures == 0 &&
                         s.seam_failures == 0 && s.cover_failures == 0 &&
                         s.mt_failures == 0 &&
                         s.tree_failures == 0 &&
                         s.rock_failures == 0 && s.flat_failures == 0 && s.site_failures == 0 &&
                         s.forage_failures == 0 &&
                         // It printed FAIL and never failed the run: the
                         // entrance check was missing from this conjunction.
                         s.entrance_failures == 0 &&
                         // ... and ADR-015's, for the same reason.
                         wall_ok && spawn_crit_ok &&
                         ns <= 1600.0 && golden_ok && sheet_ok;
        std::printf("\n%s\n", all ? "ALL CHECKS PASSED" : "FAILED");
        return all ? 0 : 1;
    }

    // The experiment: the doc's gate dumps the whole accumulated rounding
    // error on the last biome in sort order. Do the two alternative gates fix
    // it, and what do they cost in radial ordering?
    const float radii[] = {10000.0f, 20000.0f};
    const int   modes[] = {QUOTA_DOC, QUOTA_HALF_CELL, QUOTA_SOFT_FILL};
    const char* names[] = {"doc", "half-cell", "soft-fill"};
    print_header();
    for (size_t ri = 0; ri < 2; ++ri) {
        for (size_t mi = 0; mi < 3; ++mi) {
            WorldParams  w2 = wp; w2.radius = radii[ri];
            AssignParams a2 = ap; a2.quota_mode = modes[mi];
            char label[64];
            std::snprintf(label, sizeof(label), "R=%.0fkm gate=%s", radii[ri] / 1000.0f, names[mi]);
            print_summary(label, run(nseeds, w2, table, a2));
        }
    }
    return 0;
}
