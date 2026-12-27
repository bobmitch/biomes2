// ---------------------------------------------------------------------------
// The generator. Everything upstream of the golden hash lives here: the field
// function, the per-feature seeding, the layer-2 cell scatter, the world build
// and the carved terrain.
//
// It is here rather than in tools/validate because both the harness and the
// viewer need it, and because keeping hash-feeding code in one place is what
// makes CLAUDE.md invariant 9 checkable -- the metrics that legitimately use
// atan and cos/sin stay on the other side of this boundary.
//
// worldgen/ imports nothing from tools/ or engine/ (invariant 1).
// ---------------------------------------------------------------------------
#pragma once

#include "worldgen/assign/assign.h"
#include "worldgen/assign/archetypes.h"
#include "worldgen/shaders/field.h"

#include <cstdint>
#include <utility>
#include <vector>

namespace worldgen {

// Per-feature seeds: hash64(world_seed ^ FEATURE_ID). Retuning one layer must
// not reshuffle any other layer (invariant 4).
enum FeatureId : uint32_t {
    FEATURE_CONTINENT = 1u,
    FEATURE_DANGER    = 2u,
    FEATURE_CELLS     = 3u,
    FEATURE_WARP_X    = 4u,
    FEATURE_WARP_Z    = 5u,
    FEATURE_HEIGHT    = 6u,
    FEATURE_OVERHANG  = 7u,
    FEATURE_CAVE      = 8u,
    FEATURE_ENTRANCE  = 9u,
    FEATURE_TREES     = 10u,   // which cells hold a tree, and its rolls
    FEATURE_TREE_PATCH = 11u,  // the patch / clearing noise
    FEATURE_ROCKS     = 12u,   // which cells hold a rock, and its rolls
    FEATURE_ROCK_PATCH = 13u,  // the rock patch noise
    FEATURE_DETAIL    = 14u,   // layer 4's shared micro-relief
    FEATURE_FLATS     = 15u,   // layer 5b: which cells hold a flat site, and its rolls
    // Layer 0 prototype (docs/worldgen-design.md, "Layer 0, proposed"). Each
    // draw has its own id so retuning one range never reshuffles another.
    FEATURE_CONTINENT_FINE = 16u,  // the fine (~1.5 km) continent noise
    FEATURE_REGIME       = 17u,    // the regime field's noise
    FEATURE_REGIME_SCALE = 18u,    // per-seed draw: regime feature size
    FEATURE_REGIME_MEAN  = 19u,    // per-seed draw: regime mean
    FEATURE_REGIME_AMP   = 20u,    // per-seed draw: regime amplitude
    FEATURE_CAVES        = 21u,    // placed caves: which spot in a cell, and the shape's rolls
    FEATURE_FORAGE       = 22u,    // layer 10: which cells hold a patch of foragables, and its rolls
    FEATURE_DETAIL_FINE  = 23u,    // layer 4's fine micro-relief, the 4-16 m band
    FEATURE_SPAWN        = 24u,    // ADR-015 decision 4: the seed's own bearing
    FEATURE_SITES        = 25u,    // ADR-015 decision 6: layer 11's placement rolls
    FEATURE_WALL         = 26u,    // v27: the ring's plan wander and its crest noise
    FEATURE_MOUNTAINS    = 27u,    // ADR-021 decision 4 (revised): where the massifs stand, and their shapes
    FEATURE_TRUE_SUMMIT  = 28u     // ... which boss candidate is the true one: its own id, nothing visible reads it
};

inline uint64_t hash64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    uint64_t z = x;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

inline uint32_t feature_seed(uint64_t world_seed, uint32_t feature_id) {
    return static_cast<uint32_t>(hash64(world_seed ^ static_cast<uint64_t>(feature_id)) >> 32);
}

// Deterministic RNG for the cell scatter. Host-only: layer 2 is a world-init
// preprocess, not a per-sample function.
struct Rng {
    uint64_t state;
    explicit Rng(uint64_t s) : state(hash64(s)) {}
    uint32_t next() {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        const uint32_t xs  = static_cast<uint32_t>(((state >> 18) ^ state) >> 27);
        const uint32_t rot = static_cast<uint32_t>(state >> 59);
        return (xs >> rot) | (xs << ((32u - rot) & 31u));
    }
    float uniform() { return static_cast<float>(next() >> 8) * (1.0f / 16777216.0f); }
};

// --- world parameters ------------------------------------------------------
struct WorldParams {
    // R, metres: the DISC -- the sample grid, the cells, the map, residency.
    // 12 km since v38 (ADR-021 decision 5). It was 10 km, and the land filled
    // it; the land keeps its own radius below, so the 2 km ring between them
    // is the room phase 3's outer range and its flank to the sea are built in.
    float radius            = 12000.0f;
    // Where the LAND ends, metres (ADR-021 phase 2): layer 0's edge taper runs
    // over its last fifth, and the danger field (r_land) and the start's band
    // are shares of it. Held at 10 km so the inner rings keep their absolute
    // size when the disc grows -- which is decision 5's "keeping the inner
    // rings' absolute size". radius == land_radius (validate --radius 10000)
    // is the pre-v38 disc's arithmetic bit for bit.
    float land_radius       = 10000.0f;
    // m^2, held constant across R. 0.32e6 rather than the 1.28e6 the scale
    // table implies: the rule of thumb assumes a centred quota error, and it
    // is not centred, so R = 10 km needs about 4x the cells. R = 20 km passes
    // at either figure.
    float cell_area_target  = 0.12e6f;
    int   grid              = 1024;       // sample grid per side
    // A cell is a LAND cell -- given a biome by layer 3 -- when more than this
    // share of its area is land. 0 since v22: any land at all. It was 0.5,
    // and on v18's archipelago a coast's mostly-sea cells then left dry
    // ground whose four nearest cells were all ocean: no profile, no detail,
    // seabed sand, nothing grown (gaps.md, "land exists where no biome cell
    // does"). Quotas are counted in land area, so a coastal sliver costs its
    // biome only what it holds. 0.5 is the A/B (`land_cell_share=0.5`).
    float land_cell_share   = 0.0f;
    // ADR-015 decision 6's two A/Bs, and they are deliberately separate.
    // `sites` off places no records at all, which is what the layer's BUFFER
    // pin has to notice; `site_stamp` off keeps every record and leaves the
    // ground alone, which is what the SAMPLED half of the hash has to notice.
    // A layer whose features are smaller than the hash grid is invisible to
    // the samples, so which half sees what is measured rather than assumed.
    bool  sites = true;
    bool  site_stamp = true;
    // v44's A/B: `site_flatten` off lets layer 6's overhang lump over a
    // stamped site again (field.h site_overhang_keep), which is v43's ground.
    bool  site_flatten = true;
    // The roughness mask (layer4_roughness). Off puts every biome's fine
    // band back at its plain detail_fine, which is v48's ground but for the
    // fine band's octave count.
    bool  roughness = true;
    // The micro-relief's own short fade to the coast (field.h
    // layer4_detail_fade). Off fades it with the profiles over 17 m again.
    bool  detail_land = true;

    // v27's A/B: `wall_noise` off makes the ring a true circle with a flat
    // top again, which is what every measurement before v27 was taken
    // against. (Its partner, shore_spawn, went with the shore march in v36.)
    bool  wall_noise  = true;
    // v29: the ring's 3D face. Off is v28's bare cone, bit for bit.
    bool  wall_face   = true;
    bool  wall_talus  = true;
    // ADR-021 decision 4 (revised): the mountains (archetypes.json
    // `mountains`). Off is v38's world with the mountain row taking nothing
    // (validate --no-mountains, BIOMES_L0 mountains=0).
    bool  mountains   = true;

    // layer 0 stand-in
    float continent_freq    = 1.0f / 5200.0f;
    int   continent_octaves = 5;
    // The home-landmass floor, not a lift. 0 from v18 to v22: a start may be
    // a bare islet or a mainland, and finding the second is luck (the layer 0
    // proposal). ADR-015 brings it back at 0.20 -- NOT as a home landmass,
    // which is now at the RIM, but as the skirt of the Olympus massif, which
    // is the endgame and is meant to be in the same place on every seed. The
    // islandness the design cares about is the rim's, and the lift reaches
    // nowhere near it.
    // ADR-021 phase 1: 0 again, as v18-v22 had it. The floor was the skirt
    // of ADR-015's central Olympus, which has gone to the rim; a central
    // start lands on whatever the seed puts there, islet or mainland.
    float centre_floor      = 0.0f;
    // How far out the floor (and the dome below it) blend away. 0.40 is the
    // literal layer0_shape carried from the start.
    //
    // 0.20, NOT the 0.12 the olympus row claims, and the difference is the
    // whole of why the first setting was wrong. The lift fades to nothing AT
    // this radius, so blending out at the claim radius leaves the claimed
    // disc's own rim unlifted: measured, 73% land inside r 0.12 with a
    // minimum of 55%. Blending out at 0.20 puts the claim well inside the
    // lifted region -- 99.7% land, minimum 98.2%. Further out buys the last
    // 0.3% and costs the world's land fraction: 0.24 reads 31.3%, past the
    // check's band.
    float centre_radius     = 0.20f;
    // ADR-015 decision 2: the additive Olympus dome, in mask units
    // (continent_scale metres each, so 0.70 is about 98 m of continental
    // lift at the centre, with the biome profile on top). 0 is the world
    // without it, bit for bit.
    //
    // This is the dome the design doc rejected, and its objection was right
    // and still is: an additive bias at the centre puts the world's highest
    // point in the same place on every seed. Measured here, 24 of 24. For
    // Olympus that is the specification. 0.50 leaves the claimed disc at
    // 98.4% land and 1.00 at 100.0%; 0.70 reaches 99.7% and is where it
    // sits, with the look to be judged in the viewer.
    // ADR-021 phase 1: 0, Olympus is no longer at the centre.
    float dome_amp          = 0.0f;
    float edge_drop         = 1.60f;      // B
    float sea_level         = 0.0f;
    // Shifts the continent mask, which sets how much of the disc is land.
    // Chosen by eye in view.exe for v18 (-0.0540 in v16-17, solved there for
    // a 32% mean): with the v18 layer 0 it gives a 29.4% MEAN, seeds about
    // 25.5-33.3% around it, and that spread is part of the islandness. Not
    // re-solved per seed. validate --land-sweep / --land-target re-solve it
    // globally.
    float land_offset       = -0.05442f;

    // --- layer 0: land as a lottery with fences -----------------------------
    // docs/worldgen-design.md, "Layer 0, proposed". v18 ships the regime and
    // the fine continent noise at values chosen by eye in view.exe: an
    // archipelago of ~34 landmasses a seed, the spawn's holding ~22% of the
    // land. The per-seed draws, the shelf and the knee stay off (prototype).
    float fine_freq         = 1.0f / 1564.0f;   // the fine continent noise, islets
    int   fine_octaves      = 4;
    float fine_weight       = 0.63f;  // its weight where the regime is average
    float fine_regime       = 0.34f;  // weight change per std of regime (low regime, more fine)
    float regime_freq       = 1.0f / 7000.0f;   // 1 / regime feature size
    int   regime_octaves    = 3;
    float regime_mean       = 0.0f;   // mask offset where the regime is average
    float regime_amp        = 0.028f; // mask offset per std of the regime
    // ADR-021 decision 3: the regime's RADIAL BIAS (layer0_regime_bias), in
    // standard deviations of the regime, over t = (r / (r_land x
    // land_radius))^2, the danger field's own radial term, so t = 0.2 is the
    // first ring's edge before the wobble:
    // `centre` at the middle fading out by t = inner_t, `outer` coming in
    // from inner_t to outer_t and held to the land's edge. Positive is
    // continental (less fine noise, more land), negative archipelagic.
    // `regime_bias` false is the world without it, bit for bit
    // (validate --no-regime-bias, BIOMES_L0 regime_bias=0).
    bool  regime_bias         = true;
    // Swept over 48 seeds with the land re-solved to 29.4% each time
    // (validate --land-target 29.4 --regime-bias c o), centre/outer -> the
    // start's landmass as % of land, landmasses a seed, the landmass a land
    // cell is on by ring (centre..rim): 0/0 20%, 34.6, 22/21/17/14/11;
    // 1.0/-0.5 25%, 37.7; 1.5/-0.75 29%, 38.6; 1.5/-1.0 30%, 39.3,
    // 27/19/13/10/7; 2.0/-1.0 32%, 39.6; 1.5/-1.25 33%, 39.4. The centre
    // saturates near +1.85 std, where the fine noise's weight reaches 0.
    // v51: the centre 1.5 -> 0.3 (with the fine noise's own centre bias
    // below, it keeps land but breaks it into islands).
    float regime_bias_centre  = 0.3f;
    float regime_bias_outer   = -1.0f;
    // What the bias adds to land_offset while it is on, so the world keeps
    // its 29.4% mean land (re-solved: validate --land-target 29.4 solves the
    // total to -0.0382). The bias's own, so switching it off is the old world
    // and not the old world with the new offset.
    // v51: 0.0162 -> 0.02162, re-solved to 27% land (was 29.4%) with the
    // terms below on: validate --land-target 27 solves the base to -0.0490.
    float regime_bias_land    = 0.02162f;
    float regime_bias_inner_t = 0.12f;
    float regime_bias_outer_t = 0.40f;
    // v51 (feedback after ADR-022 was played: the start "too landmassy, not
    // island / archipelago enough", water travel wanted early, further to
    // reach the later biomes). Two terms the regime cannot give, because it
    // moves land and islets TOGETHER (more of one is less of the other):
    // `regime_fine_centre` adds to the FINE noise's weight over the centre,
    // fading out by inner_t as the bias does -- the land stays, broken into
    // islands by narrow channels; and `sea_bias` is a land offset (mask
    // units) coming in from t = sea_bias_t0 to the land's end, so the seas
    // between islands WIDEN outward. Both 0 is v50 bit for bit.
    // Swept over 48 seeds at 27% land, centre / fine / sea -> the start's
    // landmass as % of land, landmasses, the landmass a land cell is on by
    // ring: v50's 1.5 / 0 / 0 at 29.4% 27.9%, 38.9, 25/18/13/10/7; shipped
    // 0.3 / 0.4 / -0.06 19.0%, 48.5, 20/14/8/7/5.5, land by ring
    // 45/34/30/36/36% where v50 had 46/41/39/41/35. The sea term is full
    // from outer_t and gone by rim_t, so the outermost ring keeps its land:
    // faded across that ring instead, 2 seeds in 200 came up short of a boss
    // candidate.
    float regime_fine_centre  = 0.4f;
    float sea_bias            = -0.06f;
    float sea_bias_t0         = 0.10f;
    // ... and back out over the rim's ring, rim_t to 1 (where land ends): the
    // rim is phase 3's range, and its biomes are the tallest, so islets there
    // are what LOD agreement fails on (1.07 voxels held to the edge).
    float regime_bias_rim_t   = 0.80f;
    // Per-seed draws: when on, the three values above are drawn per seed,
    // uniformly in these ranges, each from its own feature seed.
    bool  regime_draw       = false;
    float regime_size_lo    = 2500.0f, regime_size_hi = 8000.0f;   // metres
    float regime_mean_lo    = -0.05f,  regime_mean_hi = 0.05f;
    float regime_amp_lo     = 0.0f,    regime_amp_hi  = 0.15f;
    // The shelf: seabed nearly flat at shelf_depth for about shelf_width mask
    // units below sea level, then the old slope. Width 0 is off.
    float shelf_depth       = 0.5f;   // metres
    float shelf_width       = 0.0f;   // mask units
    float shelf_regime      = 0.0f;   // width change per std of regime (low regime, wider)
    // The land knee: a seed whose raw land fraction L is over knee_k has its
    // offset lowered until land is k + (c-k)(L-k)/((L-k)+(c-k)).
    bool  knee              = false;
    float knee_k            = 0.35f;
    float knee_c            = 0.40f;
    int   knee_grid         = 256;    // coarse layer-0 grid the knee measures on

    // layer 1
    float danger_w          = 0.60f;      // the feel parameter; see tools/validate/README.md
    float danger_freq       = 1.0f / 2000.0f;
    int   danger_octaves    = 3;
    // v52: more wobble, and winding bands of danger, over the CENTRE alone
    // (field.h layer1_centre), so pockets of the next rings reach the start.
    // boost 0 and band 0 are v51's field.
    float danger_centre_boost = 0.30f;    // added to danger_w at the centre
    float danger_band       = 0.30f;      // danger along a band's middle
    float danger_band_freq  = 1.0f / 2500.0f;
    float danger_band_width = 0.12f;      // of the band noise's own value
    float danger_centre_fade = 0.35f;     // (r/r_land)^2 where both are gone: r 5 km
    // ADR-015 decision 1: danger runs INWARD, D = 1 - (r / r_land)^2 + wobble.
    // Off is the old world, bit for bit, and is what --no-invert compares
    // against.
    // ADR-021 decision 1 supersedes it: false, danger runs OUTWARD, now
    // normalised to r_land as well (layer1_danger).
    bool  danger_invert     = false;
    // Where land actually ends, which is what the inverted field normalises
    // to so that the calm band is the outer land ring and not the tapered
    // sea. Measured: 99.5% of land lies inside r 0.85 (max 1.05% past it on
    // 40 seeds), so almost nothing is clamped at the calm end.
    float r_land            = 0.85f;

    // layer 2
    float warp_amp          = 1300.0f;    // ~one cell radius
    float warp_freq         = 1.0f / 6000.0f;

    // layer 4
    float continent_scale   = 140.0f;     // metres per unit of continent mask
    float biome_freq        = 1.0f / 900.0f;
    float blend_width       = 500.0f;     // metres of cross-boundary height blend

    // layer 5
    // The flood grid's CELL, metres: the doc's 256 cells over a 20 km disc.
    // A cell and not a count since v38 (river_grid_n), so the drainage area
    // river_threshold means holds when the disc grows: left at 256 cells over
    // 24 km, a cell was 94 m, a river needed 1.44x the catchment, and rivers
    // fell from 70 a seed to 30.
    float river_cell        = 78.125f;
    float river_threshold   = 70.0f;      // upstream cells before it is a river

    // layer 6
    float overhang_freq     = 1.0f / 50.0f;
    float overhang_scale    = 30.0f;      // metres at strength 1; the ratio to the feature size is what makes an overhang possible
    float cave_freq         = 1.0f / 260.0f;
    float cave_carve        = 10.0f;      // metres of air margin inside a tunnel

    // layer 7 -- the way in. See the header comment in shaders/field.h for why
    // the caves need one at all.
    int   entrance_target    = 24;        // shafts per world, when candidates allow
    int   entrance_tries     = 240;       // candidate mouths before giving up on the target
    float entrance_step      = 4.0f;      // metres per step of the descent walk
    int   entrance_max_steps = 90;        // 360 m of path before the candidate is discarded
    // Air shallower than this is an overhang, not a cave. Without it a shaft
    // terminates one step in, under the lip it started on.
    float entrance_min_depth = 10.0f;
    float entrance_mouth     = 8.0f;      // bowl radius where it breaks the surface
    float entrance_throat    = 2.4f;
    float entrance_bowl      = 1.8f;      // extra radius at a chamber
    float entrance_bowls     = 3.5f;      // chambers along the shaft
    float entrance_falloff   = 1.5f;      // metres of feathering at the tube wall
    float entrance_branch_p  = 0.6f;      // chance of a dead-end side passage

    // Placed caves (docs/worldgen-design.md, layer 7 since v19): per-biome
    // features from archetypes.json's caves blocks, carried in the entrance
    // buffers in place of the shafts, which are not built. On since v19;
    // BIOMES_L0 "caves=0" (or validate --no-caves) turns them off for A/B.
    bool  placed_caves       = true;
};

// Layer 0's parameters for one seed, before the knee: WorldParams plus the
// per-seed draws, with the feature seeds filled in. build_world then applies
// the knee (if on) and keeps the result in SeedWorld::l0, which is what every
// caller of layer 0 reads -- CPU here, and the GPU through world_gpu.cpp.
Layer0Params make_layer0(const WorldParams& wp, uint64_t world_seed);

// ADR-021 decision 4 (revised): the seed's mountains, placed on the land
// layer 0 makes (`l0`, after the knee). The outermost ring's big ones first
// (boss candidates, their count returned), then the rest by a density that
// grows outward, then satellites beside some of them.
MountainParams make_mountains(const ArchetypeTable& table, const WorldParams& wp, const Layer0Params& l0,
                              uint64_t world_seed, int& candidates, int& parents);

// The land knee. Measures the raw land fraction on a knee_grid^2 layer-0
// grid and, when it is over knee_k, bisects l0.land_offset down until the
// grid's land count reaches the knee's target. Comparisons only. Reports the
// raw and final grid fractions and the milliseconds it took.
void apply_land_knee(Layer0Params& l0, const WorldParams& wp,
                     float& raw_land, float& knee_land, float& ms);

// "key=value,key=value": the layer 0 prototype's parameters (and layer 1's
// danger_w and danger_feat, which the viewer also has sliders for) by name.
// What BIOMES_L0 holds: the engine and the viewer both read it, and the
// viewer's Copy command writes it, so all three share these names. Feature
// sizes are in metres (`*_feat`); unknown keys are ignored. Returns how many
// keys were applied. Parsing, not generation: nothing here reaches the hash.
int apply_param_spec(WorldParams& p, const char* spec);

// Thin adapter onto the canonical field function in worldgen/shaders/field.h.
// The arithmetic lives there so the harness, the engine and the viewer cannot
// drift apart. voxel is the LOD sample spacing in metres; 0 means full detail.
static inline float layer0_height(float x, float z, float r, const Layer0Params& l0, float voxel = 0.0f) {
    return ::layer0_mask(x, z, r, l0, voxel);
}

// The flood grid's side, in cells: 256 at R 10 km, 307 at 12 km.
static inline int river_grid_n(const WorldParams& wp) {
    const int n = static_cast<int>(2.0f * wp.radius / wp.river_cell + 0.5f);
    return n > 8 ? n : 8;
}

// ADR-021 phase 2: where the land ends, as a share of the disc's radius. 1
// when the two are the same, which is every world before v38.
static inline float land_edge(const WorldParams& wp) {
    return wp.radius > 0.0f ? wp.land_radius / wp.radius : 1.0f;
}

// r_land is a share of the LAND's radius; the field takes it as a share of
// the disc's, like every other r it reads.
static inline float r_land_norm(const WorldParams& wp) {
    return wp.r_land * land_edge(wp);
}

static inline float layer1_danger(float x, float z, float r, const WorldParams& wp, uint32_t seed) {
    const bool centre = !wp.danger_invert && (wp.danger_centre_boost != 0.0f || wp.danger_band != 0.0f);
    if (!centre)
        return ::layer1_danger(x, z, r, wp.danger_w, wp.danger_freq, wp.danger_octaves, seed,
                               wp.danger_invert ? 1 : 0, r_land_norm(wp));
    const float rl = r_land_norm(wp);
    const float t = r / rl;
    const float wobble = wp.danger_w * fbm(x * wp.danger_freq, z * wp.danger_freq, wp.danger_octaves, 2.0f, 0.5f, seed);
    const float add = layer1_centre(x, z, r, wp.danger_centre_boost, wp.danger_freq, wp.danger_octaves, seed,
                                    wp.danger_band, wp.danger_band_freq, wp.danger_band_width,
                                    wp.danger_centre_fade, rl);
    return wg_saturate(t * t + wobble + add);
}

// ADR-015 decision 3. The land area outside radius r, as a share of all of
// it, read off the radial histogram build_world fills while it rasterises the
// disc -- so the solve costs no field evaluation at all. `bins` is
// kWallBins wide, bin k covering r in [k/bins, (k+1)/bins).
float wall_land_outside(const float* bins, int nbins, double total, float r);

// The radius where that share equals `target`, by bisection: 40 halvings of
// [0, 1], comparisons and + - * / only (invariant 9). Returns 0 when the
// world has no land to solve against.
float solve_wall_radius(const float* bins, int nbins, double total, float target);

// --- cell lookup -----------------------------------------------------------
// The design doc's bucket grid, sized for ~2 cells per bucket. Shared by the
// rasteriser and the contact-sheet renderer so the two cannot disagree about
// which cell a point falls in.
struct CellLookup {
    int   B = 0;
    float bucket = 0.0f, R = 0.0f;
    std::vector<std::vector<int> > buckets;

    void build(const std::vector<std::pair<float, float> >& p, float radius) {
        R = radius;
        const int n = static_cast<int>(p.size());
        B = std::max(4, static_cast<int>(std::ceil(std::sqrt(n / 2.0))));
        bucket = 2.0f * R / B;
        buckets.assign(static_cast<size_t>(B) * B, std::vector<int>());
        for (int i = 0; i < n; ++i) {
            const int bx = std::min(B - 1, std::max(0, static_cast<int>((p[i].first  + R) / bucket)));
            const int bz = std::min(B - 1, std::max(0, static_cast<int>((p[i].second + R) / bucket)));
            buckets[static_cast<size_t>(bz) * B + bx].push_back(i);
        }
    }

    // The four nearest cells, for the layer-4 height blend. Returns how many
    // were found. A 5x5 bucket neighbourhood spans several cell spacings at
    // ~2 cells per bucket, so it reaches far enough; the ring search below is
    // the fallback when it does not.
    //
    // `dist5`, when asked for, is the distance to the FIFTH nearest. The blend
    // needs it: see blend_weight in field.h for why four cells were never
    // enough on their own.
    int nearest4(const std::vector<std::pair<float, float> >& pts, float x, float z,
                 int* idx, float* dist, float* dist5 = nullptr) const {
        float best_d[5] = {3.4e38f, 3.4e38f, 3.4e38f, 3.4e38f, 3.4e38f};
        int   best_i[5] = {-1, -1, -1, -1, -1};
        const int bx = std::min(B - 1, std::max(0, static_cast<int>((x + R) / bucket)));
        const int bz = std::min(B - 1, std::max(0, static_cast<int>((z + R) / bucket)));
        for (int j = bz - 2; j <= bz + 2; ++j) {
            if (j < 0 || j >= B) continue;
            for (int i = bx - 2; i <= bx + 2; ++i) {
                if (i < 0 || i >= B) continue;
                const std::vector<int>& bk = buckets[static_cast<size_t>(j) * B + i];
                for (size_t m = 0; m < bk.size(); ++m) {
                    const float dx = pts[bk[m]].first - x, dz = pts[bk[m]].second - z;
                    const float d2 = dx * dx + dz * dz;
                    for (int s = 0; s < 5; ++s) {
                        if (d2 < best_d[s]) {
                            for (int t = 4; t > s; --t) {
                                best_d[t] = best_d[t - 1];
                                best_i[t] = best_i[t - 1];
                            }
                            best_d[s] = d2;
                            best_i[s] = bk[m];
                            break;
                        }
                    }
                }
            }
        }
        int found = 0;
        for (int s = 0; s < 4; ++s) {
            if (best_i[s] < 0) continue;
            idx[found] = best_i[s];
            dist[found] = std::sqrt(best_d[s]);
            ++found;
        }
        if (dist5) *dist5 = best_i[4] >= 0 ? std::sqrt(best_d[4]) : 3.4e38f;
        if (found == 0) {
            const int one = nearest(pts, x, z);
            if (one >= 0) {
                idx[0] = one;
                const float dx = pts[one].first - x, dz = pts[one].second - z;
                dist[0] = std::sqrt(dx * dx + dz * dz);
                found = 1;
            }
        }
        return found;
    }

    // pts passed in rather than held, so a copied or moved CellLookup cannot
    // end up pointing at a dead vector.
    int nearest(const std::vector<std::pair<float, float> >& pts, float x, float z) const {
        const int bx = std::min(B - 1, std::max(0, static_cast<int>((x + R) / bucket)));
        const int bz = std::min(B - 1, std::max(0, static_cast<int>((z + R) / bucket)));
        int   best = -1;
        float best_d2 = 3.4e38f;
        for (int ring = 0; ring < B; ++ring) {
            if (best >= 0) {
                const float safe = static_cast<float>(ring - 1) * bucket;
                if (safe > 0.0f && safe * safe > best_d2) break;
            }
            const int x0 = bx - ring, x1 = bx + ring, z0 = bz - ring, z1 = bz + ring;
            for (int j = z0; j <= z1; ++j) {
                if (j < 0 || j >= B) continue;
                for (int i = x0; i <= x1; ++i) {
                    if (i < 0 || i >= B) continue;
                    // only the ring shell
                    if (ring > 0 && i != x0 && i != x1 && j != z0 && j != z1) continue;
                    const std::vector<int>& bk = buckets[static_cast<size_t>(j) * B + i];
                    for (size_t m = 0; m < bk.size(); ++m) {
                        const float dx = pts[bk[m]].first - x, dz = pts[bk[m]].second - z;
                        const float d2 = dx * dx + dz * dz;
                        if (d2 < best_d2) { best_d2 = d2; best = bk[m]; }
                    }
                }
            }
        }
        return best;
    }
};

// Everything one seed produces, up to and including the assignment. The
// metrics, the contact sheet and the adjacency test all read this rather than
// rebuilding the world three different ways.
struct SpawnPoint {
    float x = 0.0f, z = 0.0f;
    float ground = 0.0f;     // terrain height there
    float weight = 0.0f;     // the calmest biome's blend weight there
    int   biome = -1;        // the calmest biome's index
    bool  strict = false;    // true when every test passed; false is the fallback
    // --- ADR-015 decision 4 ---
    float dirx = 1.0f, dirz = 0.0f;  // the seed's bearing, as a direction
    // How far down the relax ladder the search had to go: 0 is every
    // criterion met strictly, N is after N steps, and `relaxed_out` is past
    // the last step, where the old rule picked the point.
    int   relax_used = 0;
    bool  relaxed_out = false;
    // Per criterion, whether it was met at the point chosen, and what it
    // measured. Indexed like SpawnTable::require; -1 is "not asked".
    bool  met[8] = {false, false, false, false, false, false, false, false};
    float measured[8] = {-1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f};
    int   criteria = 0;
    int   tested = 0;        // grid points the sweep looked at
    int   candidates = 0;    // ... of them, those that passed the ground tests
    // Over every candidate, how often each criterion was the one that failed.
    // Without it a seed that meets nothing reports a row of unevaluated -1s
    // and says nothing about which criterion binds.
    int   failed[8] = {0, 0, 0, 0, 0, 0, 0, 0};
};

struct SeedWorld {
    std::vector<std::pair<float, float> > pts;
    CellLookup              lookup;
    std::vector<CellRecord> cells;
    CellGraph               graph;
    std::vector<int>        biome;
    AssignStats             stats;
    uint32_t s_cont = 0, s_dang = 0, s_wx = 0, s_wz = 0, s_height = 0;
    uint32_t s_overhang = 0, s_cave = 0, s_entrance = 0;
    uint32_t s_trees = 0, s_tree_patch = 0;
    uint32_t s_rocks = 0, s_rock_patch = 0;
    uint32_t s_detail = 0, s_detail_fine = 0, s_flats = 0, s_caves = 0;
    uint32_t s_sites = 0;
    uint32_t s_forage = 0;
    uint32_t s_spawn = 0;
    uint32_t s_wall = 0;
    // The A/B, carried on the world rather than passed: wall_near has no
    // WorldParams and three other callers would have had to thread one.
    bool wall_noise_on = true;
    bool wall_face_on  = true;
    bool wall_talus_on = true;
    float    land_fraction = 0.0f;
    // ADR-021 decision 4 (revised): the seed's massifs (field.h), the first
    // `boss_candidates` of them the outermost ring's big ones -- the potential
    // final-battle summits -- and which of those is the true one, by a hash of
    // the seed that reads nothing visible (-1 with none).
    MountainParams mountains = MountainParams();
    int      boss_candidates = 0;
    int      true_summit = -1;
    int      mountain_parents = 0;     // massifs that are not satellites
    // --- ADR-015 decision 3: the wall ---
    // Solved per seed between the raster and layer 3, so the engine, the
    // viewer and validate all read one number rather than three guesses.
    // Normalised radius; 0 when the table has no wall block.
    float    r_wall = 0.0f;
    float    r_wall_m = 0.0f;      // ... and in metres, so no caller re-derives it
    // The crest, ONE height for the whole ring, solved per seed against the
    // ground the ring actually crosses. 0 until solve_wall_crest has run,
    // and wall_apply does nothing until then -- which is what lets the
    // rivers, the flat sites and the scan itself see the world without it.
    float    wall_crest_m = 0.0f;
    float    wall_ground_max = 0.0f;   // the highest ground within its reach
    float    wall_target = 0.0f;   // the share of land it was solved to leave outside
    float    wall_outside = 0.0f;  // and the share actually outside it
    // The radial land histogram the solve reads, kept for the readings.
    static const int kWallBins = 512;
    std::vector<float> land_bins;
    // Layer 0 as this seed uses it: draws made, knee applied.
    Layer0Params l0;
    float    knee_raw_land = 0.0f;   // knee grid's land fraction before the knee
    float    knee_land = 0.0f;       // and after (equal when it did not bite)
    float    knee_ms = 0.0f;

    // --- layer 5 ---
    // The drainage network as segments, each from a grid cell to the one it
    // flows into, plus a uniform grid binning them so the carve only tests
    // the few that could be near a sample.
    struct RiverSeg {
        float ax, az, bx, bz;
        float width, depth;
    };
    std::vector<RiverSeg> rivers;
    int   rgrid_n = 0;
    float rgrid_cell = 0.0f;
    std::vector<std::vector<int> > rgrid;
    int   river_paths_to_ocean = 0;
    int   river_paths_total = 0;
    int   river_ascending = 0;   // segments that climb on the filled surface
    // ADR-021 phase 0, MEASUREMENT ONLY (nothing reads these and nothing
    // hashes them): how much of the drainage stands above sea level, how
    // steep it runs, and the basins the priority flood filled -- the lake
    // budget. A basin is a 4-connected group of land cells whose filled
    // surface stands over the base surface by more than kBasinMinDepth.
    struct Basin {
        int   cells;        // river-grid cells (step^2 each)
        float depth;        // deepest fill, metres
        float spill;        // the filled surface's level, metres
        float cx, cz;       // centroid
    };
    std::vector<Basin> basins;
    std::vector<float> river_seg_level;   // per segment: filled level at its upstream cell
    std::vector<float> river_seg_drop;    // per segment: filled drop to the next cell, metres
    // --- layer 5b ---
    // Flat sites: level pads, binned on the river grid's geometry (rgrid_n,
    // rgrid_cell) in a grid of their own. terrain_height applies them after
    // the river carve; nothing upstream of build_flats sees them.
    struct FlatSite {
        float x, z;
        float radius, shoulder;   // pad and the eased ring round it, metres
        float level;              // the pad's height
        uint32_t id;              // flat_id(i, j): the site's identity
        int   biome;              // dominant biome where it stands
    };
    std::vector<FlatSite> flats;
    std::vector<std::vector<int> > fgrid;
    // --- layer 11 (ADR-015 decision 6) ---
    // Sites: shrines, ruins, aqueducts, temples, craters, fissures, forges
    // and the sky-temple. Layer 5b's shape -- records built once per seed,
    // binned on the river grid's geometry, applied by terrain_height as
    // stamps after the flat sites and before the ring.
    //
    // What varies per SITE is here; what is the same for every site of a
    // KIND stays in the table (SiteKind), so the two cannot drift and the
    // record that goes into the golden hash is as small as the layer's
    // identity needs.
    struct Site {
        uint32_t id;          // site_id(kind, i, j): a pure function of its cell
        int   kind;           // a SiteTable::kinds INDEX, never a name
        int   biome;          // the dominant biome where it stands
        float x, z;           // the middle; for a trench, the first vertex
        float level;          // the reference height the stamp works from
        float floor_y;        // the stamped floor: level - depth (level for a pad)
        int   seg_begin, seg_count;   // its run in site_segs; 0 for a disc
    };
    struct SiteSeg { float ax, az, bx, bz; };
    std::vector<Site>    sites;
    std::vector<SiteSeg> site_segs;
    std::vector<std::vector<int> > sgrid;
    // Per kind: how many were placed, and which relax rung the placement
    // reached. A count met by RELAXING `spread` is a count check passing
    // while it defeats the spread check beside it, so the rung is reported
    // and the spread reading is taken only over the kinds that used none.
    std::vector<int> site_count, site_relax;
    // Why candidates were turned away, per kind: where, land, claimed, biome,
    // river, cave, slope, sea, ridge. A count that comes up short says
    // nothing about which test took it, and nine kinds tuned by guess is how
    // a table grows numbers nobody can explain.
    static const int kSiteRejects = 9;
    std::vector<int> site_reject;   // kinds * kSiteRejects
    std::vector<int> site_cands;    // ... and how many candidates survived every test
    int site_overlap_seen = 0;      // a belt: overlaps counted at the end of each pass
    // ADR-015 decision 6: the spawn, computed by build_world because the
    // anchored site kinds are placed FROM it. Cached and not merely passed,
    // and that is load-bearing rather than tidy: an anchored shrine's pad
    // changes terrain_height, so a second call to find_spawn after the world
    // is built would search a different world and could answer differently.
    // One world, one spawn.
    SpawnPoint spawn;
    bool       spawn_valid = false;
    // --- layer 7 ---
    // Shafts from the surface into the cave system, as 3D polylines with a
    // radius at each vertex, binned in XZ the way the rivers are. A trunk is
    // only stored if its walk ended in cave air, so entrance_count is a count
    // of connections, not of attempts.
    struct EntranceSeg {
        float ax, ay, az, ra;
        float bx, by, bz, rb;
    };
    std::vector<EntranceSeg> entrances;
    // Where each trunk breaks the surface, and how deep it had to go to find
    // air. The segment list cannot answer this after the fact: a shaft that
    // drifts sideways under lower ground has mid-shaft vertices above the
    // local surface too, and they look exactly like mouths.
    struct EntranceMouth {
        float x, y, z;
        float reach;               // metres below the surface where it broke through
        int   seg_begin, seg_count;  // this trunk's run in entrances[]; branches follow it
    };
    std::vector<EntranceMouth> entrance_mouths;
    int   entrance_count = 0;      // trunks; each reaches cave air by construction
    int   entrance_tries_used = 0;
    // Placed caves (layer 7 since v19): one per filled candidate cell, its
    // capsules a run of entrances[] (and an entrance_mouths entry, so the
    // old readers keep working). Pure functions of (biome, i, j).
    struct Cave {
        uint32_t id;               // cave_id(biome, i, j)
        int   biome;
        float x, y, z;             // the mouth: where it breaks the ground (y the ground)
        float hx, hz;              // initial heading
        float floor_y;             // the (last) chamber's floor
        float cx, cy, cz;          // the (last) chamber's centre
        float length;              // metres of tunnel, mouth to chamber
        bool  sealed;              // no mouth: a pocket only digging finds
        int   seg_begin, seg_count;
    };
    std::vector<Cave> caves;
    // Per biome: candidate cells whose centre stands on its dry land, and
    // how many of those hold a cave. The guarantee validate asserts.
    std::vector<int> cave_cells, cave_filled;
    // Why tried spots failed, summed over the cells that owed a cave and
    // ended with none: outside, biome, sea, slope, river, flat, shape.
    int cave_reject[7] = {0, 0, 0, 0, 0, 0, 0};
    std::vector<int> cave_unfilled;   // per biome: cells that owed a cave and ended with none
    float cave_wall_amp = 0.0f, cave_wall_freq = 0.2f;   // 0 amp: no wall noise
    int   egrid_n = 0;
    float egrid_cell = 0.0f;
    std::vector<std::vector<int> > egrid;

    // Highest layer-0 sample beyond r = 0.95. The edge taper assertion: land
    // must have fallen away before the rim, on every seed.
    float    max_h_outer = -1.0e9f;
};

// FNV-1a. The determinism hash is a CPU-build artifact by ADR-001: WGSL
// permits reassociation and FMA fusion, so a GPU result cannot be pinned.
inline uint64_t fnv1a(uint64_t h, uint64_t v) {
    for (int b = 0; b < 8; ++b) {
        h ^= (v >> (b * 8)) & 0xFFull;
        h *= 0x100000001B3ull;
    }
    return h;
}

// --- generator entry points -------------------------------------------------

std::vector<std::pair<float, float> > scatter_cells(const WorldParams& wp, uint32_t seed);

// Ground height before the drainage is carved. build_rivers traces against
// this; carving the surface the rivers were traced on would feed back.
float terrain_base(const SeedWorld& w, const WorldParams& wp,
                   const ArchetypeTable& table, float x, float z, float r,
                   float voxel = 0.0f);

// Distance to the nearest river segment, with that channel's shape.
float nearest_river(const SeedWorld& w, const WorldParams& wp,
                    float x, float z, float& out_w, float& out_d);

// Ground height with the drainage carved in.
float terrain_height(const SeedWorld& w, const WorldParams& wp,
                     const ArchetypeTable& table, float x, float z, float r,
                     float voxel = 0.0f);

// terrain_height without the ring: what the 2.5D height and the 3D density
// both start from, so that wall_apply and wall_face_carve read the same
// ground. See wall_face_carve in field.h for why the ring has two halves.
float terrain_height_nowall(const SeedWorld& w, const WorldParams& wp,
                            const ArchetypeTable& table, float x, float z, float r,
                            float voxel = 0.0f);

void build_rivers(SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table);

// ADR-015 decision 3: the ring's crest, ONE height per seed, solved after the
// rivers and the flat sites -- it walks the world WITHOUT the wall, which is
// only true before it has run -- and before anything reads the ring's height.
void solve_wall_crest(SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table);

// Layer 5b. After the rivers (a site keeps clear of every channel) and before
// the entrances. Tests the ground with terrain_height while w.flats is still
// empty, so a site never sees another.
void build_flats(SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table);

// The flat site whose pad or shoulder holds (x, z), or -1. `margin` widens
// the test past the shoulder (trees and rocks keep clear by tree_clear).
int flat_site_at(const SeedWorld& w, float x, float z, float margin);

// ADR-015 decision 3: whether (x, z) is on the ring, plus margin. Every
// placement layer keeps off it for the same reason it keeps off a flat site
// or a cave mouth -- the ring is not ground the world grew. The TOP matters
// as much as the face: the profile is a trapezoid, so 255 m of the 300 m
// width is dead level, and a slope test alone would let a forest grow along
// the top of the wall.
bool wall_near(const SeedWorld& w, const ArchetypeTable& table, float x, float z, float margin);
// Half the ring's width plus v30's apron: how far its own ground reaches.
float wall_clearance(const SeedWorld& w, const ArchetypeTable& table);

// ONE place the ring's parameters are assembled, because three things ask
// where the wall is -- terrain_height, wall_near and solve_wall_crest -- and
// a fourth (the GPU's constants) mirrors it. They disagreed about nothing
// while the ring was a circle; since v27 it wanders, and a caller that built
// its own params would put the exclusion zone somewhere the face is not.
WallParams wall_params(const SeedWorld& w, const ArchetypeTable& table);

// Whether (x, z) is within a placed cave's mouth bowl (1.6 x its radius,
// which covers the bowl's reach along the heading) plus margin. Trees and
// rocks keep clear.
bool cave_mouth_near(const SeedWorld& w, float x, float z, float margin);

// --- layer 11 ----------------------------------------------------------------

// A site's identity: its kind (6 bits, kSiteKindMax) and its candidate cell.
// Nothing persists a site today, so this costs nothing now and is the save
// migration not taken later -- rock_id's own argument.
inline uint32_t site_id(int kind, int i, int j) {
    return (static_cast<uint32_t>(kind & 63) << 26) |
           ((static_cast<uint32_t>(i + 4096) & 0x1FFFu) << 13) |
           (static_cast<uint32_t>(j + 4096) & 0x1FFFu);
}

// Layer 11. After the caves -- a site keeps off a cave the way it keeps off a
// river, and the cave layer's density guarantee is the harder of the two to
// satisfy, so the sites give way. Tests the ground with terrain_height while
// w.sgrid is still empty, so a site never sees another's stamp; the grid is
// built at the end, which is build_flats' own trick.
// `spawn` null places only the kinds that are not anchored to it; non-null
// places only the anchored ones, which is the second pass build_world makes
// once find_spawn has run.
void build_sites(SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                 const SpawnPoint* spawn);

// The site whose footprint (plus `margin`) holds (x, z), or -1. `kind` picks
// one kind; -1 is any.
int site_at(const SeedWorld& w, const ArchetypeTable& table, float x, float z,
            float margin, int kind = -1);

// How wide a kind's eased shoulder is: a share of the footprint, never under
// shoulder_min_m. One expression for the stamp, the claim, the placement and
// the GPU upload.
float site_shoulder(const SiteKind& k);

// The exact gap between two placed sites' shapes: point to point, point to
// polyline, polyline to polyline.
float site_gap(const SeedWorld& w, const SeedWorld::Site& a, const SeedWorld::Site& b);

// Metres to the nearest site's footprint edge, negative inside one.
float site_distance_at(const SeedWorld& w, const ArchetypeTable& table,
                       float x, float z, int kind, float want);

// THE ONE "THIS GROUND IS CLAIMED" QUESTION (ADR-015 decision 6).
//
// Metres to the edge of the nearest ground another layer has claimed -- a
// flat site's pad and shoulder, the wall's ring, a cave mouth's bowl, a
// layer-11 site's footprint -- NEGATIVE inside one.
//
// A DISTANCE and not a bool, because one caller does not want a bool:
// ForestMap re-derives layer 8 rather than calling tree_at_cell, and it takes
// the SHARE of a texel inside an exclusion so a wood's edge does not step at
// a 20 m texel. A boolean predicate would have made it re-derive the geometry
// a third time, which is the failure this function exists to end -- the ring
// needed telling in seven places and ForestMap was the one that was missed.
//
// `want` is an early-out: the result is exact while it is under `want`, and
// past that it only promises to be at least `want`. Callers asking a yes/no
// pass their own margin and pay for nothing further.
//
// `ignore_site_kind` is for the one caller that belongs TO a site: a rock
// kind bound to a site is that site's own furniture and must not be excluded
// by its claim. It is exempt from THAT kind and from no other.
// `ignore_wall` is the same exemption for v30's talus: the ring's own rubble
// is the ring's furniture, exactly as a shrine's stone is the shrine's, and a
// kind that grows ONLY on the apron cannot be excluded by the apron.
float claimed_distance(const SeedWorld& w, const ArchetypeTable& table,
                       float x, float z, float want = -3.4e38f,
                       int ignore_site_kind = -1, bool ignore_wall = false);

// What a site does to the ground at (x, z): terrain_height's own call, after
// the flat sites and before the ring.
float site_apply(const SeedWorld& w, const ArchetypeTable& table,
                 float x, float z, float h, int si);

inline bool ground_claimed(const SeedWorld& w, const ArchetypeTable& table,
                           float x, float z, float margin,
                           int ignore_site_kind = -1, bool ignore_wall = false) {
    return claimed_distance(w, table, x, z, margin, ignore_site_kind, ignore_wall) < margin;
}

// A site's identity, a pure function of its candidate cell.
inline uint32_t flat_id(int i, int j) {
    return (static_cast<uint32_t>(i) & 0xFFFFu) | ((static_cast<uint32_t>(j) & 0xFFFFu) << 16);
}

// Signed distance to the nearest entrance shaft: negative inside one. Large
// positive when the world has none near the sample.
float nearest_entrance(const SeedWorld& w, const WorldParams& wp,
                       float x, float y, float z);

// Whether any biome carves caves. Off (every cave_density 0) means layer 6
// carves nothing and layer 7 builds no shafts: a shaft is only kept if its
// walk ends in cave air, so with no caves all 240 candidate walks would run
// their 360 m and find nothing. Read by validate and the engine too, so the
// whole pipeline agrees on what "caves off" means.
bool caves_enabled(const ArchetypeTable& table);

// A placed cave's identity: biome (5 bits) and its candidate cell.
inline uint32_t cave_id(int biome, int i, int j) {
    return (static_cast<uint32_t>(biome & 31) << 27) |
           ((static_cast<uint32_t>(i + 4096) & 0x1FFFu) << 14) |
           (static_cast<uint32_t>(j + 8192) & 0x3FFFu);
}

// Placed caves (layer 7 since v19). Replaces build_entrances when
// wp.placed_caves; builds nothing when no biome has caves.per_km2 > 0.
void build_caves(SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table);

// The lowest point any cave capsule (radius and wall noise included) reaches
// under the XZ box, less pad; +3.4e38 when none reaches under it. What the
// streamer's band and the sky-access flood pad a column by, instead of one
// global depth for every column.
float cave_bottom_in_box(const SeedWorld& w, float x0, float z0, float x1, float z1, float pad);

// Layer 7. Runs after the drainage, because the walk descends against the
// finished heightfield, and writes into w.entrances only once every walk is
// done -- a half-built buffer would let one shaft terminate in another.
// Builds nothing when !caves_enabled(table).
void build_entrances(SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table);

// The biomes near a point and their normalised blend weights -- the same
// weights layer 4 mixes heights with, divided by blend_divisor, so a biome
// property blended through this fades at a coast exactly as the height does.
// Returns how many entries are filled; biome < 0 entries never appear.
int biome_mix(const SeedWorld& w, const WorldParams& wp, float x, float z,
              int* biome, float* weight);

// --- layer 8: trees -----------------------------------------------------------
// A tree is a pure function of its candidate cell (see field.h), so the id
// below is all a save needs to name one. Rotation is stored as a fraction of
// a turn: turning it into sin and cos is presentation, on the far side of the
// hash.
struct TreeInstance {
    float    x, y, z;        // trunk base on the ground, metres
    float    height;         // metres, stunting included
    float    yaw01;          // [0, 1) of a full turn
    float    lean01;         // [0, 1), the engine's to interpret
    uint32_t id;             // tree_id(i, j)
    uint16_t species;        // index into TreeTable::species
    uint16_t variant;        // which of the engine's meshes for the species, 0..255
};

inline uint32_t tree_id(int i, int j) {
    return (static_cast<uint32_t>(i + 32768) << 16) | static_cast<uint32_t>(j + 32768);
}
inline void tree_cell(uint32_t id, int& i, int& j) {
    i = static_cast<int>(id >> 16) - 32768;
    j = static_cast<int>(id & 0xFFFFu) - 32768;
}

// Every tree whose candidate cell (i, j) lies in [i0, i1) x [j0, j1), appended
// to `out` in cell order. Cell (i, j) covers [i*cell, (i+1)*cell) in x, so
// tiles that are whole multiples of the cell never share or miss one.
void trees_in_cells(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                    int i0, int j0, int i1, int j1, std::vector<TreeInstance>& out);

// Why a candidate cell holds no tree. validate --tree-reasons tabulates these
// per biome; a density that comes out far below the table's is otherwise a
// guess between seven different filters.
enum TreeReject {
    TREE_KEPT = 0, TREE_OUTSIDE, TREE_NO_LAND, TREE_CLEARING, TREE_ROLL,
    TREE_SHORE, TREE_SLOPE, TREE_RIVER, TREE_ALTITUDE, TREE_FIT_ROLL, TREE_SURFACE,
    TREE_FLAT,
    TREE_REJECT_COUNT
};

// The one tree a cell holds, if any. Same answer trees_in_cells gives.
bool tree_at_cell(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                  int i, int j, TreeInstance& out, int* reason = nullptr);

// --- layer 9: rocks -------------------------------------------------------------
// Rocks of any KIND, each a pure function of its candidate cell like a tree,
// and pinned the same way. Each kind has a grid of its own: boulders on small
// cells, outcrops on large ones that want a slope, and since v24 ADR-015
// decision 5's ore nodes on larger ones still. `kind` indexes
// ArchetypeTable::rocks.kinds -- the table's order, never a name, so no
// placement rule can test for "copper".
// The engine draws, textures (by `biome`'s rock scan) and collides them.
struct RockInstance {
    float    x, y, z;        // the rock's origin: centre of its base, set `sink` below its footprint's lowest ground
    float    ground;         // the real surface at (x, z)
    float    size;           // metres across
    float    yaw01;          // [0, 1) of a full turn
    float    tilt01;         // [0, 1), the engine's to interpret
    uint64_t id;             // rock_id(kind, i, j)
    uint16_t kind;           // which row of ArchetypeTable::rocks.kinds
    uint8_t  variant;        // which of the engine's meshes, 0..255
    uint16_t biome;          // the dominant biome where it stands: its material
};

// A rock's save identity. 64 bits, not 32, and the reason is not the kind
// count: a kind's CELL is data, so a legal table with a small cell would
// overflow a tight i/j field and two rocks would quietly share an identity.
// 24 signed bits each is the whole shipping world at any cell the loader
// allows (see kRockCellMin). Nothing persists a rock today, so widening it
// costs nothing now and is the save migration not taken later.
inline uint64_t rock_id(int kind, int i, int j) {
    return (static_cast<uint64_t>(kind & 0xFFFF) << 48) |
           ((static_cast<uint64_t>(i + 8388608) & 0xFFFFFFull) << 24) |
           (static_cast<uint64_t>(j + 8388608) & 0xFFFFFFull);
}

enum RockReject {
    ROCK_KEPT = 0, ROCK_OUTSIDE, ROCK_NO_LAND, ROCK_CLEARING, ROCK_ROLL, ROCK_SHORE,
    ROCK_SLOPE, ROCK_RIVER, ROCK_SURFACE, ROCK_TREE, ROCK_GIVE_WAY, ROCK_FLAT,
    ROCK_REJECT_COUNT
};

// The one rock of `kind` a cell holds, if any.
bool rock_at_cell(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                  int kind, int i, int j, RockInstance& out, int* reason = nullptr);

// Every rock of `kind` whose cell lies in [i0, i1) x [j0, j1), in cell order.
void rocks_in_cells(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                    int kind, int i0, int j0, int i1, int j1, std::vector<RockInstance>& out);

// --- layer 10: forage -----------------------------------------------------------
// Plants to pick (berries, so far): per species a grid of candidate cells,
// each holding at most one PATCH of a few plants a metre or two apart. Like a
// tree, a plant is a pure function of its cell -- forage_id names it, and a
// save records only which plants were picked and when. What a plant gives
// and how long it takes to grow back are the engine's.
struct ForageInstance {
    float    x, y, z;        // the plant's foot, on the real ground
    float    yaw01;          // [0, 1) of a full turn
    float    size01;         // [0, 1), the engine's to interpret
    uint32_t id;             // forage_id(species, plant, i, j)
    uint16_t species;        // index into ForageTable::species
    uint8_t  plant;          // which plant of its patch, 0..3
    uint8_t  variant;        // which of the engine's meshes, 0..255
};

inline uint32_t forage_id(int species, int plant, int i, int j) {
    return (static_cast<uint32_t>(species & 15) << 28) | (static_cast<uint32_t>(plant & 3) << 26) |
           ((static_cast<uint32_t>(i + 4096) & 0x1FFFu) << 13) | (static_cast<uint32_t>(j + 4096) & 0x1FFFu);
}

enum ForageReject {
    FORAGE_KEPT = 0, FORAGE_OUTSIDE, FORAGE_NO_LAND, FORAGE_NONE, FORAGE_ROLL, FORAGE_SLOPE,
    FORAGE_SHORE, FORAGE_RIVER, FORAGE_CLEAR, FORAGE_SURFACE, FORAGE_NO_TREES,
    FORAGE_REJECT_COUNT
};

// The patch of `species` cell (i, j) holds, appended to `out` plant by plant
// (none: false). Plants stand on the real surface, clear of trunks, rocks,
// rivers, flat sites and cave mouths, and a patch on a slope is kept less
// often, down to never at the species' max_slope.
bool forage_at_cell(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                    int species, int i, int j, std::vector<ForageInstance>& out, int* reason = nullptr);

// Every plant of `species` whose cell lies in [i0, i1) x [j0, j1), in cell order.
void forage_in_cells(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                     int species, int i0, int j0, int i1, int j1, std::vector<ForageInstance>& out);

// Layer 6. Positive is rock, negative is air; the sign change is the surface.
float terrain_density(const SeedWorld& w, const WorldParams& wp,
                      const ArchetypeTable& table, float x, float y, float z,
                      float voxel = 0.0f);

// terrain_density for a caller that walks a COLUMN: everything that does not depend
// on y (the height, the biome blend, the site under it) is worked out once.
// density_at(density_column(x, z), y) is terrain_density(x, y, z) bit for bit --
// it is how terrain_density is written.
struct DensityColumn {
    float x, z, voxel, r;
    float h, h_ground;       // the 2.5D height, with and without the ring
    BiomeProfile p;
    int   site;              // the layer 11 site over it, -1 none
    bool  arch;              // ... and it is a 3D arch
};
DensityColumn density_column(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                             float x, float z, float voxel = 0.0f);
float density_at(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                 const DensityColumn& c, float y);

// Metres of still water over the seabed at (x, z), from layer 0 and the shelf
// alone; 0 on land. Rivers and lakes are not in it. The readings use it for
// what can be waded.
float still_water_depth(const SeedWorld& w, const WorldParams& wp, float x, float z, float r);

// One seed, from scatter through quota assignment to drainage.
SeedWorld build_world(uint64_t world_seed, const WorldParams& wp,
                      const ArchetypeTable& table, const AssignParams& ap);

// --- the player's start ------------------------------------------------------
// The point nearest the world's centre that stands well inside the CALMEST
// biome (lowest danger_preferred -- nothing here knows its name): its blend
// weight at least kSpawnCore there and a majority on a ring round it, dry,
// gentle ground on that ring too, clear of rivers and of tree trunks. A pure
// function of the seed. Downstream of the golden hash -- it moves nothing --
// but it uses only + - * / and sqrt anyway, so every OS starts in one place.
// If no point qualifies, the land point where the calmest biome weighs most.
// The struct itself is declared above SeedWorld, which caches one: part of
// layer 11 is placed FROM the spawn, so build_world computes it.

// Which connected landmass each CELL belongs to, over the cell graph, and -1
// for a cell that is not land. ADR-015 decision 4 wants every criterion met
// "on foot on the same landmass", and the cell graph is the same
// approximation validate's islandness reading already uses.
void land_components(const SeedWorld& w, std::vector<int>& comp, int& count);

// The landmass at a point, or -1. Its cell's component.
int landmass_at(const SeedWorld& w, const std::vector<int>& comp, float x, float z);
SpawnPoint find_spawn(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table);

// ADR-021 decision 4 (revised). Each massif's summit as the finished ground
// has it -- the highest point over a window round its centre (+-0.6 of its
// base radius) -- host-side, after the world is built. validate and the
// engine's startup report read them.
struct MountainPeak { float x, y, z; float base; };
void mountain_peaks(const SeedWorld& w, const WorldParams& wp, const ArchetypeTable& table,
                    std::vector<MountainPeak>& out);

}  // namespace worldgen
