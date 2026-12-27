// The biome archetype contract (design doc: "Biome archetype contract").
// All tuning is data. Nothing in this header or its implementation branches on
// a biome's name or identity -- `name` exists for diagnostics only.
#pragma once
#include <string>
#include <utility>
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
    // ADR-021 decision 4 (revised): the MOUNTAIN row, placed by geometry --
    // every land cell whose mean mountain lift clears the snowline -- and not
    // by quota. Set by the loader from the mountains block.
    bool     on_mountain      = false;
    // A row with no place in the generated world at all: olympus, which a
    // mountain becomes only when the final boss is triggered (engine work,
    // later). Not placed, not a quota, not required present.
    bool     reserved         = false;
    bool placed_by_geometry() const { return centre_radius > 0.0f || on_mountain; }
    bool has_quota() const { return !placed_by_geometry() && !reserved; }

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
    // The roughness mask's reach in this biome: detail_fine_amp is scaled
    // between `rough` lo (the smoothest patch) and hi (the roughest).
    float    rough_lo = 1.0f, rough_hi = 1.0f;
    // ADR-021 phase 6d: karst terraces in this biome's height (`terrace`:
    // step_m between treads, riser the share of a step that is the riser);
    // step 0 is none. field.h layer4_terrace.
    float    terrace_step = 0.0f, terrace_riser = 1.0f, terrace_fine = 1.0f;
    // ADR-021 6e: strata (field.h strata_carve), metres of density cut; 0 none.
    float    strata_m = 0.0f;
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
    // ADR-021 phase 6: a multiplier on a species' height band where THIS
    // biome plants it (`trees.scale`, a map by species name; 1 where absent),
    // so forest's oaks are ancient and taiga's spruce towers while the same
    // species elsewhere keeps its own band. Blended across a border by each
    // biome's share of the species picked (tree_at_cell), so a tree on the
    // line is neither. Indexed like TreeTable::species.
    std::vector<float> tree_scale;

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
    // --- ADR-015 decision 5's two exceptions, phase 4 ---------------------
    // Tin beds and meteoric iron are not placed by a biome density: they are
    // placed by a SITE. Two more tests from the same closed set `max_slope`
    // and `slope_lo/hi` belong to, not a second placement mechanism -- a rock
    // stays a pure function of (kind, i, j) on its own candidate grid, so
    // rock_id, the tile streamer, the colliders and rocks_in_cells are
    // untouched. Decision 5 calls these "placement RULES the rock layer does
    // not have", and a rule is a test.
    //
    // `site` is a SiteTable::kinds index, resolved from a name at load, so no
    // placement rule ever compares a name (invariant 7's rule one level
    // down); -1 is "not bound to a site". A name no site kind has is refused
    // rather than ignored, because a typo would otherwise be a kind that
    // never grows anywhere, in silence.
    std::string site_name;     // diagnostics, and what the loader resolves
    int   site       = -1;
    float site_margin_m = 0.0f;   // how far outside the stamp it may still sit
    // ADR-021 phase 6c: a ring round the site's middle the kind keeps to
    // (`site_ring_m`), metres from its centre or polyline; hi 0 is none.
    float site_ring_lo = 0.0f, site_ring_hi = 0.0f;
    // Metres BELOW sea level the base needs. RockTable::shore only ever says
    // "above", and "tin beds only below sea level" is the other half of the
    // rule the site test does not carry. 0 means the kind does not ask.
    float below_sea_m = 0.0f;
    // v34: a BANK within reach. Ground standable with the head out -- no
    // deeper than shore_depth_m under sea level -- must lie within
    // shore_within_m of the rock, on one of sixteen bearings. Tin is worked
    // by diving DOWN to it, and ADR-015 phase 7 keeps that from ever being a
    // long swim out: stamina, which only swimming under way spends, is what
    // bounds how far a player can go from land. 0 means the kind does not ask.
    float shore_within_m = 0.0f;
    float shore_depth_m = 1.0f;
    // --- v30: BOUND TO THE RING, the same shape as `site` above -----------
    // The ring's apron is the ring's own furniture, exactly as a shrine's
    // stone is the shrine's: a kind with this set grows ONLY on the talus,
    // is exempt from the ring's own claim (nothing else may stand there, and
    // the rubble must not be excluded by the rubble), and skips the rock
    // patch noise, which exists to clump loose rock into fields and leave
    // the rest of a biome bare -- an apron is already clumped, by the cliff.
    //
    // Its density is the ROW'S, not a per-biome one: the ring crosses
    // whatever biomes it crosses and the rubble under a cliff does not care
    // which, so authoring ten identical entries would be ten chances to
    // disagree. The loader refuses on_wall without one.
    bool  on_wall    = false;
    float wall_density = 0.0f;   // chance a candidate cell on the apron holds one
    // The size multiplier AT THE FOOT, rising to 1 at the toe: big blocks
    // roll further, which is what sorts a real talus slope.
    float wall_grade = 0.45f;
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
    // The ROUGHNESS mask's period (field.h layer4_roughness): patches of
    // quiet and loud fine relief this far across. 0 is off.
    float rough_period = 0.0f;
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
    float river_clear  = 15.0f;   // metres between the shoulder and the ring (named when it was a channel's too, until v48)
    float shore        = 2.0f;    // metres above sea level the pad needs
    float tree_clear   = 3.0f;    // metres past the pad no tree or rock stands
    bool  present      = false;
};

// ADR-015 decision 3: the wall. One closed ring whose radius is SOLVED per
// seed (worldgen::solve_wall_radius) so that the land outside it equals the
// outside tiers' own quota plus a pocket allowance. A fixed radius cannot: at
// r 0.7 a seed holds 29.8% of its land outside, measured, and the per-seed
// spread of the solved radius is about 600 m.
// The steepest a talus apron's foot may be, rise over run. The character
// climbs tan(50 deg) = 1.19, and the apron exists to be walkable.
static const float kTalusMaxSlope = 1.0f;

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

    // v27: the ring is not a circle and its top is not a plane. TWO noises,
    // and what separates them is LOD AGREEMENT rather than taste.
    //
    // The PLAN wander moves the ring's RADIUS, and a radius moved by d moves
    // the height by d times the skirt's gradient -- crest / (taper *
    // half_width), about 13 m of height per metre of radius at the shipping
    // numbers. So it may NOT fade with the voxel: faded, a coarse LOD would
    // put the face somewhere else and disagree with LOD 0 by the whole crest.
    // It is instead kept long enough to be resolved at the coarsest voxel and
    // never faded (wall_ring_radius passes voxel 0, which octave_weight reads
    // as "no fade").
    //
    // The CREST noise is a HEIGHT, so it fades like every other octave in
    // layer 4 and at worst disagrees by its own amplitude. That bounds it:
    // every octave of base period P has faded by a voxel of about P/2, so
    // crest_noise_m must stay under crest_period_m / 2 or a mid LOD
    // disagrees with LOD 0 by more than its own voxel.
    //
    // ONE-SIDED, and that is not a style choice. wall_apply lifts towards the
    // crest, and the crest is solved to beat the highest ground the ring
    // crosses; noise that only ADDS leaves that minimum intact, so the ring
    // stays closed by construction. Subtractive noise anywhere on the top
    // reopens the failure a relative crest was measured into: 2759 places
    // over 200 seeds where a player walks over the top and DOWN.
    float wander_m        = 0.0f;    // plan: how far the ring's radius wanders
    float wander_period_m = 600.0f;
    float crest_noise_m   = 0.0f;    // the top and the upper face, one-sided
    float crest_period_m  = 120.0f;

    // v29: THE FACE. Read by the 3D density alone (wall_face_carve), which is
    // the only place it CAN be read -- the comment on that function has the
    // arithmetic, and the short version is that a heightfield has one sample
    // per column while this cliff is a column 280 m tall, so the 2.5D ring
    // cannot put a ledge, a bed or an overhang on its own face at any price.
    //
    // These are RADIAL metres, which is the honest unit for a near-vertical
    // surface: it is how far the face moves perpendicular to itself, and so
    // what the silhouette and the shading actually follow. The same relief
    // written as a height would be face_relief_m * 12.6, which is why the
    // height-domain bound crest_noise_m is held to does not apply.
    float face_relief_m   = 0.0f;    // 0 = a bare cone, as v27 and v28 shipped
    float face_period_m   = 180.0f;  // horizontally, along the face
    float face_stretch    = 4.0f;    // y sampled this much slower: vertical flutes
    float face_keep       = 0.25f;   // share of its lift a gully must leave standing
    int   face_octaves    = 4;
    float strata_m        = 0.0f;    // radial metres of bedding; 0 = none
    float strata_period_m = 24.0f;   // bed spacing, in metres of ALTITUDE
    float strata_tilt     = 0.22f;   // how fast a bed wanders in plan; 0 = dead level

    // v30: THE TALUS APRON at the foot, a HEIGHTFIELD term where the face is
    // a density carve -- see wall_talus in field.h for why a pile of debris
    // belongs in the height and a cliff does not.
    //
    // The two gradients are DERIVED, not authored: rise * (1 + curve) / run
    // at the foot and rise * (1 - curve) / run at the toe. The loader refuses
    // a foot gradient over kTalusMaxSlope, which is what keeps the apron a
    // RAMP -- the character climbs 50 degrees (tan 1.19) and an apron it
    // cannot climb is a second wall in front of the first, which is the one
    // thing this must not be.
    float talus_rise_m = 0.0f;    // 0 = no apron, as v29 shipped
    float talus_run_m  = 42.0f;   // out from the foot
    float talus_curve  = 0.65f;   // 0 a straight cone, -> 1 concave
    float talus_vary   = 0.0f;    // how much the FACE's noise sizes the cone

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
    // A plant must stand within this of a tree trunk (0: anywhere). Fallen
    // branches lie under the trees that dropped them; they still keep the
    // trunks' own 1.4 m clearance, so this must be well over it.
    float near_trees_m = 0.0f;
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
    float segment     = 8.0f;   // metres per tunnel segment
    float wall_noise  = 0.8f;   // metres of wall roughness
    float wall_period = 5.0f;   // metres
    float max_grade   = 0.6f;   // drop over run of the tunnel, so it can be walked
    bool  present     = false;
};

// Caps on the sites table. NOTHING MAY TRUNCATE IN SILENCE: each of these is
// a refusal in the loader, never a clamp, because a site quietly dropped is a
// world that differs between two tables nobody can tell apart.
//   kSiteKindMax  -- site_id packs the kind in 6 bits
//   kSiteCountMax -- a kind's count a world
//   kSiteSegMax   -- segments in one trench's polyline
const int kSiteKindMax  = 64;
const int kSiteCountMax = 64;
const int kSiteSegMax   = 32;

// --- ADR-015 decision 6: the sites layer (layer 11) ------------------------
//
// Shrines, ruins, aqueducts, temples, craters, fissures, forges and the
// sky-temple. Layer 5b's shape exactly: records built once per seed on the
// CPU, binned on a grid, applied by terrain_height as stamps after the flat
// sites. What a site MEANS -- who is summoned there, what it holds, which
// tablet stands in it -- is game/data/sites.json and is not phase 4's.

// What a site does to the ground. A CLOSED VOCABULARY the data composes,
// which is decision 0's rule: a new kind of SITE is a row, and only a new
// kind of CHANGE is new code.
//
// Three of the five are ONE verb. `flat_apply` pulls the ground to a level
// over a footprint and eases back across a shoulder, and nothing in it
// requires the level to be the pad's own mean or the footprint to be a disc:
// pass `mean - depth` and it sinks the site, measure the distance to a
// polyline instead of to a point and it cuts a channel. Only `bowl` (a
// curved floor under a raised rim) and `terraces` (steps) are new geometry.
enum SiteStamp {
    SITE_STAMP_NONE     = 0,   // a record that changes no ground at all
    SITE_STAMP_PAD      = 1,
    SITE_STAMP_SUNKEN   = 2,   // a pad whose level is `depth_m` under the ground
    SITE_STAMP_TRENCH   = 3,   // a sunken channel along a wandering polyline
    SITE_STAMP_BOWL     = 4,
    SITE_STAMP_TERRACES = 5,
    SITE_STAMP_ARCH     = 6    // ADR-021 6e: 3D only -- a rock arch over a one-segment polyline
};

// Where a sunken stamp takes its floor from. Decision 6 leaves this open and
// calls it a look call, so it is DATA and the other stays reachable: `mean`
// balances cut and fill and can leave a lip on sloping ground, `min` puts the
// floor under everything the footprint sampled.
enum SiteLevelFrom { SITE_LEVEL_MEAN = 0, SITE_LEVEL_MIN = 1 };

// Terrain tests a kind may ask for, from a closed set. `on_ridge` is split in
// two because "a pass or ridge" is two different shapes: a summit is a local
// maximum, a pass is a saddle -- descending along one axis and rising across
// it -- and gate-shaped content belongs on a route rather than on a peak.
struct SiteNeeds {
    float max_slope   = 1.0e9f;   // rise over run across the footprint
    float above_sea_m = -1.0e9f;  // the FLOOR this far above sea level
    float below_sea_m = -1.0e9f;  // ... or this far below it
    bool  on_high_ground = false; // a local maximum: most directions descend
    bool  on_saddle      = false; // a pass: one axis descends, the other rises
    // v53: BESIDE another biome -- the ground some way within beside_m of the
    // middle is mostly that biome's (its raw blended weight at least a half).
    // The hermit's hut stands in the meadow at the wood's edge, which no
    // weight at the site's own middle can say. -1 asks nothing.
    int   beside   = -1;
    float beside_m = 0.0f;
};

// Which side of the ring a kind may sit on. An ENUM rather than a bool so
// that a story gate standing AT the wall (decision 3 leaves that open) is one
// more value and one more row, not a schema change and a save migration.
enum SiteWhere { SITE_OUTSIDE = 0, SITE_INSIDE = 1, SITE_EITHER = 2 };

// Which candidate wins when more offer themselves than the count wants.
// `hash` is a deterministic random subset with no positional bias; `highest`
// takes the highest ground, which is what makes "the Olympus summit" true
// rather than approximated.
enum SiteOrder { SITE_ORDER_HASH = 0, SITE_ORDER_HIGHEST = 1 };

struct SiteKind {
    std::string name;            // diagnostics, and the key other rows name it by
    // The footprint, metres: what the stamp works over, what the claim
    // covers, and what spacing is measured between. It is on the ROW and not
    // inside `stamp` because a kind needs a footprint even when it changes no
    // ground -- a ruin claims its ground, keeps trees off it and holds its
    // rubble without levelling anything.
    float radius_m   = 10.0f;
    float shoulder   = 0.6f;     // the eased ring, as a share of the radius ...
    float shoulder_min_m = 6.0f; // ... never under this

    int   stamp      = SITE_STAMP_NONE;
    int   level_from = SITE_LEVEL_MEAN;
    float depth_m    = 0.0f;     // sunken, trench, bowl: under the reference level
    float rim_m      = 0.0f;     // bowl: the lip thrown up round it
    int   steps      = 3;        // terraces
    float rise_m     = 1.5f;     // terraces: the drop per step
    // Trench: a wandering polyline rather than a disc. `half_width_m` is the
    // channel's own half width; radius_m is the claim round each vertex.
    float length_m     = 0.0f;
    float half_width_m = 0.0f;
    float turn         = 0.25f;  // how far a segment may swing from the last
    int   segments     = 8;

    SiteNeeds needs;
    int   where = SITE_OUTSIDE;
    int   order = SITE_ORDER_HASH;

    // ANCHORED TO THE SPAWN (ADR-015 decision 6's "one within 1.5 km of
    // spawn", and decision 7's opening loop, which stalls without it).
    //
    // The guarantee has to be made from THIS end, and the measurement is what
    // settled it. Tried the other way round first -- a spawn CRITERION,
    // near_site_kind, asking for a shrine within 1.5 km on foot -- and it
    // read 105 of 200 seeds strict against a 95% bar, with the shrine binding
    // on 125 and 57 seeds dropping it altogether. The reason is the
    // archipelago: four shrines scattered over 32 landmasses a seed are
    // almost never on the spawn's own, and `spread` pushing them apart makes
    // that worse rather than better. A shrine PLACED from the spawn is on the
    // spawn's landmass by construction, which is the kind of argument the
    // river flood and the cave walk are built on.
    //
    // The cost is that part of layer 11 runs after find_spawn, so build_world
    // calls it and caches the answer -- which is also what stops two callers
    // getting two different spawns once a stamp has moved the ground.
    bool  anchor_spawn = false;
    float anchor_min_m = 0.0f;    // never nearer than this: a pad over the
    float anchor_max_m = 0.0f;    // spawn would move the ground under it
    // ADR-022: `anchor.landmass` "any" -- the pick may be on any landmass
    // (the hermit's hut: if the nearest qualifying forest is across water,
    // getting there is part of the journey). "home", the default, keeps the
    // spawn's own landmass until the last rung, which is the shrine's rule.
    bool  anchor_any_landmass = false;
    // v51: "prefer" -- the spawn's own landmass within [min_m, max_m] first,
    // then ANY landmass in that range, and only then past max_m. The hermit:
    // with no boat yet a hut across a 300 m strait cannot be reached, so a
    // forest on the start's own island wins when there is one in range.
    bool  anchor_prefer_home = false;
    // v53: "all" -- EVERY site of the kind is taken by the anchor's rule, the
    // nearest first and each at least apart_m from the last, rather than one
    // near the start and the rest scattered over the world. The smith's camps:
    // the story picks one of them later, and any of them must be reachable.
    bool  anchor_all = false;
    float anchor_apart_m = 0.0f;

    // How many a world. Either an absolute count drawn per seed from
    // [count_min, count_max], or a density over the kind's own biomes' land.
    int   count_min = 0, count_max = 0;
    float per_km2   = 0.0f;

    // The minimum angular separation between two sites of this kind, as the
    // COSINE of the angle rather than the angle. Not a convenience: the test
    // is `dot(a, b) < spread_cos` and turning degrees into a cosine at load
    // is libm feeding an ORDERED search, which is the precise shape of
    // failure invariant 9 exists for -- glibc and the MSVC CRT disagree by an
    // ULP and a borderline pair swaps. 1.0 means no spread is asked.
    float spread_cos = 1.0f;
    float spacing_m  = 0.0f;     // to any other site; 0 takes SiteTable's

    // Per biome, the minimum blended weight this kind needs there. Indexed
    // like ArchetypeTable::biomes; 0 means the kind does not grow in it.
    std::vector<float> biome_min;
    // Load time only: the names the row listed, resolved into biome_min once
    // the biomes are read (they are parsed after this block, because the
    // biomes refer to tree, rock and forage kinds by name and those have to
    // exist first). Cleared when resolved; a name no biome has is refused.
    std::vector<std::pair<std::string, float> > biome_names;
    std::string beside_name;     // needs.beside's biome, resolved with them
};

struct SiteTable {
    std::vector<SiteKind> kinds;
    float spacing_m   = 150.0f;  // between any two sites, unless a kind says
    float clear       = 4.0f;    // metres past a footprint nothing else is placed
    float shore       = 1.0f;    // metres above sea level a dry site's ground needs
    int   blend_sharpen = 2;     // biome blend weights to this power, as rocks
    bool  present     = false;
};

// ADR-015 decision 4: where a seed puts its one spawn point.
//
// A CLOSED VOCABULARY of checks that the data composes, which is decision 0's
// rule -- a new kind of thing is a new row, and only a new VERB is new code.
// Every check is measured from the spawn and, since a start you cannot walk
// out of is no start, on the same landmass as it.
enum SpawnCheck {
    SPAWN_NEAR_SHORE          = 0,  // flint: a beach. Was near_shore_or_river until v48
    // 1 was near_river (clay on a bank, depth for a waterwheel), retired at
    // v48 with the rivers' water: layer 5's channels are dry valleys.
    SPAWN_NEAR_ORE_KIND       = 2,  // an ore node of a named kind
    SPAWN_NEAR_SITE_KIND      = 3,  // a site of a named kind (the first shrine)
    SPAWN_SAME_LANDMASS       = 4,  // explicit, for a check that wants only that
    // v28: NOT within this far of the ring. Every other check is "near
    // something"; this is the one that is "clear of something", and it
    // exists because v27 moved the walk to the ring's MEDIAN and barely
    // touched its tail -- `pocket` widens the band and cannot lift the
    // floor, so a seed that started a minute from the wall still did.
    SPAWN_FAR_FROM_WALL       = 5,
    // v54: a named biome's edge within this far on foot and NOT nearer than
    // `min_m`: close enough to find, never on the doorstep.
    SPAWN_NEAR_BIOME          = 6,
    SPAWN_CHECK_COUNT         = 7
};

struct SpawnCriterion {
    int         check = SPAWN_NEAR_SHORE;
    std::string what;        // diagnostics: what the player is meant to find
    std::string kind;        // the ore or site kind, or the biome, for the three that take one
    // `kind` resolved to an INDEX at load -- a row of RockTable::kinds for
    // near_ore_kind, of SiteTable::kinds for near_site_kind -- so the search
    // never compares a name and invariant 7's rule, no kind name in a
    // placement rule, holds inside find_spawn too. Both were faked at phase 2
    // (copper as any outcrop, the shrine as any flat site) and neither is
    // now: the ore kinds landed at v24, the site kinds at v25.
    int         kind_index = -1;
    // For the "near" checks: how far away still counts, 0 meaning the spawn
    // block's reach_m. For SPAWN_FAR_FROM_WALL it is the MINIMUM instead --
    // the same field on purpose, so the relax ladder's `set_within` loosens
    // that check by lowering the distance it demands, exactly as it loosens
    // the others by raising theirs, and the ladder needs no fourth verb.
    float       within_m = 0.0f;
    // near_biome alone: no ground of that biome nearer than this. No rung
    // loosens it but dropping the criterion.
    float       min_m = 0.0f;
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
    // ADR-021 decision 2: candidates lie within this share of the LAND radius
    // (WorldParams::r_land x R) of the centre. 0 is the old 0.9 R sweep.
    float band = 0.0f;
    std::vector<SpawnCriterion> require;
    std::vector<SpawnRelaxStep> relax;
    bool  present = false;
};

// ADR-021 decision 4, revised 2026-12-17: mountains scattered by the seed,
// lifting land only (field.h mountain_one has the shape). Metres throughout.
struct MountainTable {
    bool  present = false;
    int   count = 15;                   // parents a world, satellites extra
    float height_lo_m = 61.0f;          // prominence over the land at the foot
    float height_hi_m = 610.0f;
    // Skewed small, growing outward: a height is lo + (hi - lo) u^k with k
    // going from skew_centre at the centre to skew_rim at the land's edge, in
    // the danger rings' area coordinate t.
    float skew_centre = 3.5f, skew_rim = 1.4f;
    // The chance a candidate is kept, from the centre (t 0) to the rim (t 1).
    float density_centre = 0.12f, density_rim = 1.0f;
    float radius_lo = 2.6f, radius_hi = 4.0f;   // base radius / height
    float radius_min_m = 220.0f;
    float elong_lo = 1.0f, elong_hi = 2.2f;
    float asym_hi = 0.35f;
    float warp = 0.22f;
    float spur_k = 1.3f;
    float spur_depth = 0.35f;
    float crag = 0.10f;
    float crag_period_m = 160.0f;
    float land_margin = 0.10f;          // continent mask units the lift fades in over
    float satellite_chance = 0.45f;
    // The boss candidates: at least `outer_count` mountains of outer_min_m
    // or more in the outermost ring (t >= outer_t), no two closer in bearing
    // than outer_spread_cos.
    int   outer_count = 3;
    float outer_min_m = 305.0f;
    float outer_t = 0.8f;
    float outer_spread_cos = 0.5f;
    float snowline_m = 50.0f;           // the mountain row takes cells whose lift clears this
    // Near the start (the centre, since ADR-021 phase 1): no massif's centre
    // within near_clear_m of the origin, and at most near_max within
    // near_within_m. The centre is the continental land, so without a cap
    // the count is made up there once the outer islands are full.
    float near_clear_m = 3000.0f;
    float near_within_m = 5000.0f;
    int   near_max = 3;
    int   row = -1;                     // which biome row the mountains are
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
    MountainTable mountains;
    SiteTable sites;
    SpawnTable spawn;
    // ADR-021 6e: the ONE strata field every biome's `strata_m` scales -- a
    // period (metres between beds) and how much slower x and z run than y.
    float strata_period = 0.0f, strata_tilt = 0.1f;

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
