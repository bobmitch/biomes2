// The biome archetype contract (design doc: "Biome archetype contract").
// All tuning is data. Nothing in this header or its implementation branches on
// a biome's name or identity -- `name` exists for diagnostics only.
#pragma once
#include <string>
#include <vector>
#include <cstdint>

namespace worldgen {

struct BiomeArchetype {
    std::string name;              // diagnostics only; never used for logic

    // --- placement (layer 3) ---
    float    area_fraction    = 0.0f;   // share of LAND area; all entries sum to 1
    float    danger_band_min  = 0.0f;   // [min, max] of D this biome may occupy
    float    danger_band_max  = 1.0f;
    float    danger_preferred = 0.0f;   // target D; drives the assignment cost
    uint32_t adjacency_mask   = 0u;     // bitmask of biomes this one must not border
    bool     allow_island     = true;
    // ADR-015: which progression tier this row belongs to, 1 (the start) to 5.
    // 0 means untiered. Nothing in the engine branches on a tier NUMBER either;
    // the one rule that reads it is "tier <= WallTable::outside_tier may only
    // take cells outside the wall", and the wall's radius is sized from the
    // same predicate -- one predicate, two callers, so they cannot disagree.
    int      tier             = 0;
    // ADR-015 decision 2: a row placed by GEOMETRY rather than by quota. When
    // over 0, this biome takes every land cell whose centroid is inside this
    // normalised radius and no other cell, its land is taken out of the quota
    // denominator, and area_fraction is ignored.
    //
    // Why not a quota: the Olympus disc is a FIXED 4.5 km2 while a seed's
    // total land runs 84-107 km2, so its share swings 4.2%-5.4% -- plus or
    // minus 13% around any fixed area_fraction, against a quota tolerance of
    // 10%. A fixed fraction fails the quota check on both tails.
    float    centre_radius    = 0.0f;

    // --- height profile (layer 4) ---
    float    base_elevation = 0.0f;
    float    amplitude      = 0.0f;
    uint32_t octaves        = 4u;
    float    lacunarity     = 2.0f;
    float    gain           = 0.5f;
    float    ridge_blend    = 0.0f;
    float    flatness       = 1.0f;
    // Metres of the shared micro-relief (DetailTable) this biome carries:
    // hummocks, swales and low banks below the profile's finest octave.
    float    detail_amp     = 0.0f;
    // Metres of the FINE micro-relief (DetailTable's fine band, 4-16 m):
    // hummocks and tussock-scale lumps under the detail field's own 18 m
    // floor. Its own field and seed, so this and detail_amp are independent.
    float    detail_fine_amp = 0.0f;
    // Chance a flat-site candidate cell (FlatTable) in this biome holds a
    // site, before the terrain tests. 0 = none.
    float    flat_chance    = 0.0f;

    // --- volumetric (layer 6) ---
    float    overhang_strength = 0.0f;
    float    cave_density      = 0.0f;
    float    cave_depth_min    = 0.0f;
    float    cave_depth_max    = 0.0f;

    // --- placed caves (layer 7, docs/worldgen-design.md) ---
    // per_km2 is the GUARANTEED density: the biome's candidate grid has cells
    // of 1 km / sqrt(per_km2), and every cell inside the biome holds one cave
    // unless every retry inside it fails. 0 = none. The rest is the shape.
    float cave_per_km2      = 0.0f;
    float cave_mouth[2]     = {0.0f, 0.0f};   // mouth radius, metres
    float cave_tunnel[2]    = {0.0f, 0.0f};   // tunnel path length, metres
    float cave_radius[2]    = {0.0f, 0.0f};   // tunnel radius, metres
    float cave_turn         = 0.0f;           // heading wander per segment
    float cave_depth[2]     = {0.0f, 0.0f};   // chamber floor below the mouth's ground, metres
    int   cave_chambers     = 1;
    float cave_chamber[2]   = {0.0f, 0.0f};   // chamber width, metres
    float cave_chamber_h[2] = {0.0f, 0.0f};   // chamber height, metres
    float cave_sealed       = 0.0f;           // chance of no mouth: a pocket only digging finds

    // --- surface ---
    uint32_t material_id        = 0u;
    float    water_level_offset = 0.0f;

    // --- trees (layer 8) ---
    // Chance a candidate cell holds a tree inside a patch, and the share of
    // the biome's area that is patch rather than clearing. Both 0 when the
    // biome has no trees block.
    float    tree_density = 0.0f;
    float    tree_cover   = 0.0f;
    // Relative weight per species, indexed like TreeTable::species.
    std::vector<float> tree_species;

    // --- rocks (layer 9) ---
    // The chance a candidate cell inside a rock patch holds one, per kind,
    // indexed like RockTable::kinds. All 0 when the biome has no rocks block.
    std::vector<float> rock_density;
    float    rock_cover    = 0.0f;  // the share of the biome that is rock patch

    // --- forage (layer 10) ---
    // Chance a candidate cell holds a patch, per species, indexed like
    // ForageTable::species. All 0 when the biome has no forage block.
    std::vector<float> forage;
};

// One tree species. `form` and everything the engine reads under "shape" are
// presentation; placement reads only the height and altitude ranges.
struct TreeSpecies {
    std::string name;              // diagnostics, and the key biomes refer to it by
    std::string form;              // which mesh generator draws it; worldgen ignores it
    float height_min = 10.0f, height_max = 20.0f;   // metres
    float alt_lo = -1.0e9f, alt_hi = 1.0e9f;        // metres above sea level
};

struct TreeTable {
    float cell          = 4.0f;     // candidate spacing, metres
    float patch_freq    = 0.0045f;  // cycles per metre of the patch/clearing noise
    float patch_edge    = 0.10f;    // noise units over which a patch edge thins out
    float max_slope     = 0.80f;    // rise over run; steeper ground holds no tree
    float shore         = 0.8f;     // metres above sea level a trunk needs
    float altitude_ramp = 60.0f;    // metres of fade inside each end of a species' band
    int   blend_sharpen = 4;        // biome blend weights to this power for trees
    std::vector<TreeSpecies> species;
};

// One class of rock (layer 9): boulders, or outcrops set into slopes.
// worldgen::rock_id packs a kind in 16 bits and each cell index in 24 SIGNED
// bits. The CELL IS DATA now, so a legal table could reach past that and two
// rocks would share an identity with nothing said: the loader refuses a cell
// too small to index. 0.125 m keeps the index inside its field out to a
// 1,000 km world, a hundred times the shipping radius.
const int   kRockKindMax = 1024;
const float kRockCellMin = 0.125f;

// One KIND of rock (layer 9): the plain boulder and outcrop, and since v24
// ADR-015 decision 5's ore nodes. An open LIST, layer 10's shape exactly -- a
// new kind of thing is a new row, and only a new VERB is new code.
//
// Placement reads every field down to `priority`. `form` says which mesh
// family draws it and worldgen ignores it, as TreeSpecies::form does; what a
// kind YIELDS and what it looks like are the engine's own (archetypes.json's
// "look" and "harvest" per row), never the hash's.
struct RockKind {
    std::string name;          // diagnostics, and the key biomes refer to it by
    std::string form;          // which mesh family draws it; worldgen ignores it
    float cell      = 8.0f;    // candidate spacing, metres
    float size_min  = 0.4f;    // metres across; skewed to the small end (cubic)
    float size_max  = 4.0f;
    float sink      = 0.25f;   // share of the size set below the ground
    float max_slope = 1.5f;    // rise over run; steeper ground holds none
    // Outcrops want a slope: kept with weight 0 at slope_lo rising to 1 at
    // slope_hi. Boulders leave both 0, which keeps every slope.
    float slope_lo  = 0.0f;
    float slope_hi  = 0.0f;
    // A kind keeps clear of every kind of STRICTLY HIGHER priority, which is
    // what "a boulder keeps clear of every outcrop" was before there were
    // kinds. A number rather than the list's order, because the order of rows
    // in a file is presentation and a world-shaping rule may not move when
    // someone groups the ores by tier; and not a per-kind `clear_of` name
    // list, which is N^2 entries to maintain for what is one axis -- the
    // small loose thing gives way to the big fixed one.
    int   priority  = 0;
};

// Layer 4's micro-relief: ONE noise field shared by every biome, scaled by
// each biome's detail_amp. Scaling a shared field and blending the results is
// blending heights, not noise parameters, so it is safe across a border.
struct DetailTable {
    float period  = 72.0f;   // metres, the coarsest octave
    int   octaves = 3;
    float gain    = 0.5f;
    // The fine band, a SECOND field of the same shape at a shorter period
    // and with its own seed and its own per-biome amplitude. One field
    // covering 72 m down to 4 m would tie the two bands' amplitudes to
    // `gain`, and v17 tuned the coarse band by eye; two fields let the
    // ground be bumpy underfoot without changing what it looks like from a
    // hilltop. 16 / 8 / 4 m: the last is eight voxels at LOD 0, so it is
    // resolved where it matters and fades early enough not to cost LOD
    // agreement.
    float fine_period  = 16.0f;
    int   fine_octaves = 3;
};

// Layer 5b, flat sites: rare level ground, a pure function of a candidate
// cell like a tree, placed where the land is already gentle and pulled level
// to the mean of its own pad, with an eased shoulder.
struct FlatTable {
    float cell         = 320.0f;  // candidate spacing, metres
    float radius_min   = 14.0f;   // level pad radius, metres
    float radius_max   = 36.0f;
    float shoulder     = 0.6f;    // shoulder width as a share of the radius ...
    float shoulder_min = 10.0f;   // ... never under this, metres
    float max_grade    = 0.08f;   // rise over run the ground may already have across it
    float river_clear  = 15.0f;   // metres between the shoulder and a channel's edge
    float shore        = 2.0f;    // metres above sea level the pad needs
    float tree_clear   = 3.0f;    // metres past the pad no tree or rock stands
    bool  present      = false;
};

// ADR-015 decision 3: the wall. One closed ring whose radius is SOLVED per
// seed (worldgen::solve_wall_radius) so that the land outside it equals the
// outside tiers' own quota plus a pocket allowance. A fixed radius cannot: at
// r 0.7 a seed holds 29.8% of its land outside, measured, and the per-seed
// spread of the solved radius is about 600 m.
struct WallTable {
    // Rows with tier <= outside_tier may only take cells outside the ring.
    int   outside_tier = 1;
    // Room above those tiers' quota, as a share of it: what the higher tiers
    // have to work with outside the wall, which is where the danger pockets
    // near spawn come from. 0.15 gives 13% of outside land to them.
    float pocket     = 0.15f;
    // What a row ABOVE outside_tier pays to take a cell outside the ring.
    //
    // A COST, never a bar: the higher tiers are meant to reach outside, and
    // those reaches are the danger pockets the wobble puts near spawn, which
    // ADR-015 decision 1 says are what make seeds worth comparing. What they
    // are not meant to do is take outside land by SORT ORDER. Cells are
    // assigned in ascending danger, so without this the rows whose preferred
    // danger sits just inside the ring's own band win the cells just outside
    // it before the start tiers reach them -- measured, forest came out 20%
    // under its quota and glacier and rift absorbed it, with 25 cells a seed
    // falling through to the overflow pass.
    //
    // Raising `pocket` does not fix that and the sweep says why: a wider
    // outside band hands the same rows more to take, so the pocket reading
    // climbed with it (17.3% at 0.15, 26.2% at 0.35) while the quota error
    // barely moved. The room has to be protected, not merely provided.
    float inside_pull = 0.0f;
    float width_m    = 300.0f;   // the whole ring, across
    float taper      = 0.15f;    // the share of the half width the skirt takes
    float rise_m     = 90.0f;    // the crest over whatever ground is under it
    float abs_m      = 110.0f;   // ... and over sea level, whichever is higher
    bool  present    = false;    // the table had a wall block
};

struct RockTable {
    std::vector<RockKind> kinds;
    float patch_freq    = 0.006f;  // cycles per metre of the rock patch noise
    float patch_edge    = 0.12f;
    float shore         = 0.3f;    // metres above sea level a rock's base needs
    int   blend_sharpen = 2;       // biome blend weights to this power for rocks
    bool  present       = false;   // the table had a rocks block
};

// One kind of foragable plant (layer 10): patches of a few plants, one patch
// at most per candidate cell. Placement reads only these; what a plant gives
// and how fast it grows back are the engine's (archetypes.json's "item",
// "yield", "regrow_days"), never the hash's.
struct ForageSpecies {
    std::string name;              // diagnostics, and the key biomes refer to it by
    float cell         = 40.0f;    // candidate spacing, metres
    int   plants_min   = 1;        // plants a patch tries for
    int   plants_max   = 3;
    float patch_radius = 2.5f;     // metres from the patch's middle a plant may stand
    float spacing      = 0.7f;     // metres between two plants of a patch
    float max_slope    = 0.5f;     // rise over run; the keep chance falls to 0 there
    float shore        = 1.0f;     // metres above sea level a patch needs
};

struct ForageTable {
    std::vector<ForageSpecies> species;
    int  blend_sharpen = 4;        // biome blend weights to this power, as trees
    bool present       = false;
};

// Placed caves, the shared part (each biome's shape is in BiomeArchetype).
struct CaveTable {
    int   tries       = 12;     // spots tried inside a cell before it holds none
    float cover       = 3.0f;   // metres of rock kept over everything past the mouth
    float max_slope   = 0.6f;   // rise over run at the mouth
    float shore       = 3.0f;   // metres above sea level the mouth needs
    float river_clear = 10.0f;  // metres between the mouth and a channel's edge
    float segment     = 8.0f;   // metres per tunnel segment
    float wall_noise  = 0.8f;   // metres of wall roughness
    float wall_period = 5.0f;   // metres
    float max_grade   = 0.6f;   // drop over run of the tunnel, so it can be walked
    bool  present     = false;
};

// ADR-015 decision 4: where a seed puts its one spawn point.
//
// A CLOSED VOCABULARY of checks that the data composes, which is decision 0's
// rule -- a new kind of thing is a new row, and only a new VERB is new code.
// Every check is measured from the spawn and, since a start you cannot walk
// out of is no start, on the same landmass as it.
enum SpawnCheck {
    SPAWN_NEAR_SHORE_OR_RIVER = 0,  // flint: a beach or a gravel bank
    SPAWN_NEAR_RIVER          = 1,  // clay on a bank, or depth for a waterwheel
    SPAWN_NEAR_ORE_KIND       = 2,  // an ore node of a named kind
    SPAWN_NEAR_SITE_KIND      = 3,  // a site of a named kind (the first shrine)
    SPAWN_SAME_LANDMASS       = 4,  // explicit, for a check that wants only that
    SPAWN_CHECK_COUNT         = 5
};

struct SpawnCriterion {
    int         check = SPAWN_NEAR_SHORE_OR_RIVER;
    std::string what;        // diagnostics: what the player is meant to find
    std::string kind;        // the ore or site kind, for the two that take one
    // near_ore_kind's `kind` resolved to a row of RockTable::kinds at load,
    // so the search never compares a name and invariant 7's rule -- no kind
    // name in a placement rule -- holds inside find_spawn too. Sites have no
    // table yet, so near_site_kind keeps its string (and its fake).
    int         kind_index = -1;
    float       within_m = 0.0f;   // 0 means "the spawn block's reach_m"
    float       min_depth_m = 0.0f;
    bool        bank = false;
};

// One step of the relax ladder, applied in order when nothing meets the full
// list. Three verbs, so that a step is data rather than a path expression:
// widen one criterion, widen the global reach, or stop requiring a criterion.
enum SpawnRelax { RELAX_SET_WITHIN = 0, RELAX_SET_REACH = 1, RELAX_DROP = 2 };

struct SpawnRelaxStep {
    int   verb = RELAX_DROP;
    int   index = 0;      // which criterion, for SET_WITHIN and DROP
    float to = 0.0f;      // the new distance, for the two SET verbs
};

struct SpawnTable {
    float reach_m = 400.0f;        // how far "near" is, unless a criterion says
    std::vector<SpawnCriterion> require;
    std::vector<SpawnRelaxStep> relax;
    bool  present = false;
};

struct ArchetypeTable {
    std::vector<BiomeArchetype> biomes;
    float sea_level = 0.0f;
    TreeTable trees;
    RockTable rocks;
    DetailTable detail;
    FlatTable flats;
    CaveTable caves;
    ForageTable forage;
    WallTable wall;
    SpawnTable spawn;

    size_t size() const { return biomes.size(); }
    const BiomeArchetype& operator[](size_t i) const { return biomes[i]; }
};

// Throws std::runtime_error naming every violated invariant at once.
// These are the startup asserts the design doc requires -- checked when the
// table is loaded, never per-sample.
void validate_archetypes(const ArchetypeTable& t);

// Loads, resolves adjacency names to a symmetric mask, then validates.
ArchetypeTable load_archetypes(const std::string& path);

}  // namespace worldgen
