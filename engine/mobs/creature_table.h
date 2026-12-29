// ---------------------------------------------------------------------------
// The creature table: game/data/creatures.json (ADR-007). Kinds -- what a
// creature is, how it moves and perceives -- and spawn rules -- where, how
// often, how many. Gameplay data: never in the golden hash, and worldgen
// never reads it. Biomes are named here and resolved to indices against the
// archetype table at load, so the engine code knows no biome by name
// (invariant 7).
// ---------------------------------------------------------------------------
#ifndef ENGINE_MOBS_CREATURE_TABLE_H
#define ENGINE_MOBS_CREATURE_TABLE_H

#include "engine/conditions.h"
#include "engine/damage.h"
#include "engine/character/quad_body.h"
#include "engine/character/satyr_body.h"

#include <string>
#include <vector>

namespace worldgen { struct ArchetypeTable; }

namespace engine {
namespace mobs {

// How a creature gets about (ADR-007 decision 4). Only ground and
// amphibious move in phase 4; the rest need 3D navigation.
enum class Move { Ground, Amphibious, WaterSurface, WaterDeep, Air };
// Its body for blows and eyes: small (r 0.3, h 0.8), human (r 0.4, h 1.8),
// large (r 0.6, h 2.4), giant (r 0.7, h 5.1: the player's body x 3).
enum class Size { Small, Human, Large, Giant };
// What it does about being alight (docs/adr-034): goes on as it was, runs about,
// or makes for water. scripts/creatures/on_fire.lua is the last two.
enum class OnFire { Fight, Panic, Water };

struct CreatureKind {
    std::string id, name;
    // The body: "player" (the player's own pack, tinted and scaled),
    // "quadruped" (built from `body`, ADR-017 decision 5) or "satyr" (the male
    // pack on a goat's legs, engine/character/satyr.h; it moves as the player's).
    std::string model = "player";
    bool quadruped() const { return model == "quadruped"; }
    bool satyr() const { return model == "satyr"; }
    QuadBody body;
    SatyrBody satyr_body;
    float tint[3] = {1.0f, 1.0f, 1.0f};  // multiplies the body's albedo (linear)
    Move move = Move::Ground;
    Size size = Size::Human;
    // How much bigger than the player's own body it is DRAWN (ADR-015 phase
    // 6: the Satyr Lord is the player's mesh, scaled). Match it to the size
    // class's capsule -- `large` is 2.4 m against the player's 1.7 -- or the
    // drawn head goes through what the body walks under.
    float scale = 1.0f;
    float health = 40.0f;
    float walk_speed = 1.4f, run_speed = 5.0f;
    // How fast its body moves against the clips' own time: idling, swinging,
    // landing, and turning round. 0.5 is a giant's lumber. The GAIT is not in
    // it: feet keep to the ground, so a big body's walk slows by its stride
    // (3x the scale at 1.5x the speed is half the steps).
    float tempo = 1.0f;
    // STRAND HAIR (docs/adr-029): a groom of game/data/hair.json, grown on this
    // kind's own body; none for almost everything, which its shader does for.
    std::string hair;
    std::string pelt;                    // a second groom, over the body (its `pelt` flag set)
    // An items.json id whose held mesh is in its right hand (docs/adr-025).
    std::string holds;
    // Perception (engine/mobs/perception.h).
    float hear_range_m = 20.0f, hear_threshold_db = 34.0f;
    float view_range_m = 50.0f, view_cone_deg = 45.0f, dark_gain = 1.0f;
    // How far above or below level it sees, degrees; 90 or more: no limit
    // (the cone is horizontal).
    float view_vertical_deg = 60.0f;
    // What a blow of its own does (engine/mobs/combat.h). A kind with no
    // `attack` block, or damage 0, cannot strike: it can only follow and
    // stare. The script decides WHEN (c:attack()); these are the arithmetic.
    struct Attack {
        float damage = 0.0f;       // health off the player
        DamageMix types;           // ... and how it hurts
        float builds[kConditions] = {0, 0};   // of each condition (engine/conditions.h)
        float reach_m = 2.0f;      // its chest to theirs, when the blow LANDS
        float windup_s = 0.5f;     // the telegraph: step out of reach and it misses
        float recover_s = 1.5f;    // after a swing, before the next
        float arc_deg = 100.0f;    // the total width it must still be facing them in
        float stamina = 0.0f;      // ... taken as well, if they have it
        // COMMITTED (docs/adr-031): this long before the blow lands its facing
        // and its feet are set, whatever its script asks, so stepping round it
        // is a miss. Before that it follows its mark.
        float commit_s = 0.35f;
        float follow_s = 0.3f;     // ... and this long past the blow it stands planted: the opening
        // PRESSING (docs/adr-035). Until commit_s it turns to its mark every
        // frame, and with `advance` (1 its walk, 2 its run) goes on at them
        // through the whole windup. 0: it stands.
        int   advance = 0;
        // A LEAP: from a standstill, leap_m along its facing over the last
        // leap_s of the windup, and down on them.
        float leap_m = 0.0f, leap_s = 0.22f;
        // The width it may turn within, about the way it faced as it began;
        // whoever is out of that as the blow lands is not hit.
        float track_deg = 360.0f;
        bool presses() const { return advance > 0 || leap_m > 0.0f; }
        // A move of moves.json its body makes of it (docs/adr-030), on the blow's
        // own clock; none: the library's one swing.
        std::string move;
        float poise = 0.0f;        // what it wears off the poise of whom it strikes (docs/adr-033)
    };
    Attack attack;
    // How much of that it takes itself before it staggers, and for how long
    // (engine/poise.h). 0: it never does.
    float poise = 0.0f, stagger_s = 1.0f;
    // How hard its hide, or what it wears, is on whatever strikes it: a blow
    // wears the tool by this times what flesh does (items.json `wear`).
    float hide = 1.0f;
    // What gets through to it of each type of damage (engine/damage.h).
    DamageTakes takes;
    // How much must be built before it bleeds, or catches fire; 0: never.
    float gives_in[kConditions] = {40.0f, 30.0f};
    OnFire on_fire = OnFire::Fight;
    std::string script;                  // game/scripts/<script>
    // A PERSON, not prey (ADR-022 decision 8): `npc: true` in its row. No
    // blow of the player's, of a creature's or of a tree's touches it,
    // nothing fears or hunts it by `any` or `foreign` (only by naming it),
    // and E beside it talks (progression.h's on_npc_talk).
    bool npc = false;
    // QUALITY STARS (ADR-017 decision 1): the most this kind may roll, of
    // the table's `stars` list. -1 is "as many as the list has"; the Satyr
    // Lord is 0 -- a boss is tuned as one row.
    int max_stars = -1;
    // WHAT A KILL LEAVES (ADR-017 decision 2): each entry rolls its chance,
    // then a count in [count_min, count_max], times the star level's
    // `drops`. Item ids are items.json's, checked against it by the caller
    // (this table does not know the items).
    struct Drop {
        std::string item;
        int count_min = 1, count_max = 1;
        float chance = 1.0f;
        float star_chance = 0.0f;   // added to the chance per star (a starred goat's horns)
    };
    // Ids this kind was known by: a save naming one gets this kind (the goat
    // was the mouflon). CreatureTable::find answers to them.
    std::vector<std::string> was;
    std::vector<Drop> drops;
    // WHAT ITS BODY BURSTS INTO (docs/adr-018 decision 6): which particle
    // rows (particles.json ids, so a kind can bleed black with no colour
    // override anywhere -- a colour is a row), the chunks' palette, and how
    // much of it there is against the table's own numbers. A kind with no
    // `gore` block takes the defaults (red blood, meat and bone).
    struct Gore {
        std::string blood = "gore_blood", mist = "gore_mist", bits = "gore_bits";
        struct Chunk {
            int shape = 0;                        // 0 meat, 1 bone, 2 fleece
            float colour[3] = {0.48f, 0.11f, 0.10f};   // sRGB as typed
            float share = 1.0f;
        };
        std::vector<Chunk> chunks;
        float amount = 1.0f;
        float splat_colour[3] = {0.44f, 0.05f, 0.04f};   // sRGB: what it leaves on the ground
    };
    Gore gore;
    // WHO IT IS AFRAID OF AND WHO IT GOES FOR (ADR-017 decision 4). Each is
    // a set of kinds plus three words: `player`, `foreign` (any creature
    // whose home biome is known and not this kind's) and `any` (every other
    // kind). Resolved at load; an unknown name is refused.
    struct Relation {
        bool player = false, foreign = false, any = false;
        std::vector<int> kinds;
    };
    Relation fears, hunts;
    // Its native biome: the row's `home`, else its first spawn rule's.
    // -1 for none (a summoned boss), and a creature with no home is never
    // foreign to anyone.
    int home = -1;
    std::string home_name;
};

// One star above none (ADR-017 decision 1). `chance` is CONDITIONAL --
// Valheim's level-up roll: the first row's chance gives a first star, and
// having it, the second row's a second. The multipliers are ABSOLUTE: a
// two-star creature has its row's health, not the first row's times it.
// The burst's own numbers (creatures.json's top-level `gore` block;
// docs/adr-018 decision 6).
struct GoreTuning {
    float swell_after_s = 0.6f, swell_s = 1.5f, swell = 1.25f, twitch_deg = 6.0f;
    float chunks_per_kg = 0.3f;
    int   chunks_min = 6, chunks_max = 40;
    float chunk_m[2] = {0.07f, 0.17f};
    float chunk_life_s = 20.0f;
    int   max_chunks = 160;
    float blast_m = 4.0f, blast_speed = 6.5f, blast_lift = 2.5f, knock_ms = 4.0f;
    float fade_s = 1.2f;
    // Splats (phase 4): how many rays the burst casts for them (times the
    // slider), how far they reach, how big a splat is and how long it lies.
    int   splats = 14;
    float splat_reach_m = 3.0f;
    float splat_m[2] = {0.35f, 1.0f};
    float splat_life_s = 20.0f;
};

struct StarLevel {
    float chance = 0.0f;
    float health = 1.0f, damage = 1.0f, drops = 1.0f, scale = 1.0f;
    float poise = 1.0f;                  // its own and its blow's
};

struct SpawnRule {
    int kind = -1;
    int biome = -1;                      // archetype index
    std::string biome_name;
    float min_weight = 0.6f;             // the biome's blended weight at the point
    int max_per_zone = 2, max_active = 4;
    float interval_h = 1.0f;             // game hours between a zone's attempts
    float chance = 0.35f;
    float hour_from = 0.0f, hour_to = 24.0f;   // of day; wraps when from > to
    int group_min = 1, group_max = 1;
    float min_player_m = 20.0f, min_same_m = 24.0f;
    // A HERD (ADR-017 decision 7): with group_r > 0 the rest of a group
    // spawn within group_r of the first, and only the first keeps
    // min_same_m from its kind -- or a herd could never be one. 0 is the
    // old rule: each member anywhere in the zone.
    float group_r = 0.0f;
    // The ground it wants: the gradient (rise over run) in [slope_min,
    // slope_max], and no tree trunk within clear_of_trees_m (0: no test).
    float slope_min = 0.0f, slope_max = 10.0f;
    float clear_of_trees_m = 0.0f;
};

struct ZoneTuning {
    float size_m = 64.0f;      // the forage and rock tiles' grid
    float active_m = 128.0f;   // a zone whose centre is this near the player wakes
    float release_m = 160.0f;  // ... and freezes again past this (hysteresis)
    int   max_drawn = 31;      // bodies drawn, nearest first
    // Nothing spawns within this of an INTERACTABLE piece (a workbench, a
    // bed, a campfire, a spit -- PieceDef::interactable), so a camp is safe
    // ground. And no one sleeps with a hostile creature this near their bed.
    float clear_of_build_m = 20.0f;
};

class CreatureTable {
public:
    bool load(const char* path, const worldgen::ArchetypeTable& biomes, std::string& error);
    int find(const std::string& id) const;   // -1 if none
    // A star level's numbers: 0 is none (every multiplier 1), past the list
    // the last row.
    const StarLevel& level(int stars) const;
    // The most stars kind k may have.
    int max_stars(int kind) const;
    // Whether kind a is afraid of / goes for kind b (ADR-017 decision 4).
    bool fears(int a, int b) const;
    bool hunts(int a, int b) const;

    std::vector<CreatureKind> kinds;
    float poise_back_s = 6.0f, poise_immune_s = 1.5f;   // every kind's (the `poise` block)
    std::vector<StarLevel> stars;            // [0] is ONE star
    std::vector<SpawnRule> spawns;
    ZoneTuning zones;
    GoreTuning gore;
    // THE MORE THE TOUGHER (docs/adr-036 decision 9): a blow does a creature 1 / (1 + this) of
    // its harm for one more player within `company_m` of it, 1 / (1 + twice this) for two.
    float tougher = 0.3f, company_m = 100.0f;
};

}  // namespace mobs
}  // namespace engine

#endif
