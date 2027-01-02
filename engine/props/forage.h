// ---------------------------------------------------------------------------
// Things to forage: layer 10's plants (worldgen/world.h, forage_at_cell)
// near the player -- streamed, drawn, picked, and grown back.
//
// ZONES, NOT A WORLD LIST. Valheim keeps its world in 64 m zones: a zone's
// contents are generated when a player first comes near, and what changed
// is kept as per-object records (its ZDOs). Here the generation half is
// free -- a plant is a pure function of its cell, so a zone can be rebuilt
// from the seed whenever it is needed and thrown away when it is not -- and
// the record half is only what the player CHANGED: picked plants, by id,
// with the game time they were picked (`picked_`). So: 64 m tiles round every
// player, generated on a worker as they come into reach (RockField's shape)
// and dropped when they leave it, over a sparse map of picks that is the
// only thing saved. A BVH would buy nothing: every query is "near the
// player", which the tile grid answers by construction, and the set changes
// as the player walks, which a BVH would have to rebuild.
//
// REGROWTH is by the game clock: a plant bears again `regrow_days` game days
// after it was picked (archetypes.json forage species; strawberries 3). No
// timer runs anywhere: ripe(id) compares the clock with the pick's time.
//
// DRAWING: procedural meshes made here (a rosette of trifoliate leaves on
// stalks, berries at its rim, flowers while it grows back), instanced on the
// terrain's root signature after the rocks, as the mushrooms are; lit by
// the sun with its shadow, the sky, the bounce and the local lights. They
// cast no shadow. The grass is cleared from under each plant (the foliage
// bake's bare mask, `clear_tops`), or 50 cm of meadow hides them.
// ---------------------------------------------------------------------------
#ifndef ENGINE_FORAGE_H
#define ENGINE_FORAGE_H

#include "engine/props/sea_beds.h"
#include "engine/world/stream_at.h"
#include "engine/world/touched.h"
#include "worldgen/world.h"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace engine {

class Forage {
public:
    static constexpr float kTileM = 64.0f;
    static constexpr float kStreamRadius = 150.0f;
    static constexpr float kClearRadius = 0.45f;   // grass kept off round a plant's foot, metres

    // What a species gives and how it grows back (the engine's half of its
    // archetypes.json entry), and how it looks.
    // What a plant IS to the player. A Plant is picked with E and grows
    // back; a Branch lies on the ground and is picked with E; a Sapling is
    // STRUCK -- by any swing, bare fists included -- and each blow knocks
    // `yield` of its item onto the ground at its foot, until `strikes`
    // blows have stripped it. A Stone lies on the ground like a branch and
    // is picked with E; it never comes back (regrow_days 0). A Sponge is cut
    // from the sea floor with E and grows again from the stub it leaves.
    enum class Form { Plant, Sapling, Branch, Stone, Sponge };
    struct Species {
        std::string name;
        std::string item;              // an id in game/data/items.json
        Form  form = Form::Plant;
        int   strikes = 0;             // > 0: struck, not picked; blows to strip it
        int   yield_min = 1, yield_max = 1;   // a pick, or one blow
        float regrow_days = 3.0f;      // <= 0: never -- picked or stripped, it is gone for good
        float size = 1.0f;             // metres across, roughly; a sapling's height, a branch's length
        float leaf[3] = {0.20f, 0.38f, 0.12f};    // sRGB as typed
        float berry[3] = {0.80f, 0.08f, 0.10f};
        float flower[3] = {0.96f, 0.95f, 0.90f};
        float bark[3] = {0.40f, 0.31f, 0.22f};
        float stone[3] = {0.50f, 0.48f, 0.45f};
        float sponge[3] = {0.72f, 0.55f, 0.24f};
    };

    struct Hit {
        uint32_t id = 0;
        int species = -1;
        float pos[3] = {0, 0, 0};
        float dist = 0.0f;             // along the ray
    };

    Forage();
    ~Forage();

    // The species, out of archetypes.json's `forage` block and then its
    // `sea_forage` block's (sea_beds.h), which worldgen knows nothing of.
    bool init(const char* archetypes_path, std::string& error);
    void shutdown();
    bool ready() const { return ready_; }
    // The layer's world. Starts the worker; drops tiles and picks.
    void set_world(const worldgen::SeedWorld* w, const worldgen::WorldParams* wp,
                   const worldgen::ArchetypeTable* table);

    // Tiles in anybody's reach (stream_at.h): one that somebody still wants is
    // not dropped for another. `settle` waits for them (a still, a test). True
    // when the resident set changed. The boxes of new plants, whoever they are
    // near, are handed to `on_new` (the foliage re-bakes what it has of them).
    using BoxFn = std::function<void(const float lo[3], const float hi[3])>;
    bool update(const std::vector<StreamAt>& at, bool settle, const BoxFn& on_new = BoxFn());

    // The ripe plant the ray from `eye` along `dir` is on, within `reach` of
    // `hand` and in front of `occluder` metres of ray.
    bool aim(const float eye[3], const float dir[3], const float hand[3], float reach, float occluder,
             double now, Hit& out) const;
    // Picks a ripe plant: how many of its species' item it gives (0: not
    // there, or not ripe). Never a struck kind (a sapling).
    int pick(uint32_t id, double now);

    // A STRUCK kind (a sapling) the ray from `eye` meets, within `reach` of
    // `hand` -- its stem, foot to crown -- and in front of `occluder`.
    bool aim_strike(const float eye[3], const float dir[3], const float hand[3], float reach,
                    float occluder, double now, Hit& out) const;
    // THE STRUCK KINDS AS A SWING FINDS THEM (the swing volume,
    // engine/player/swing_volume.h): every ripe sapling whose foot is within
    // `radius` of `p`, as its stem (foot to crown, aim_strike's own
    // tolerance at the bottom of it) and its crown (wide, up in the leaves).
    struct StrikeShape {
        uint32_t id = 0;
        int species = -1;
        float foot[3] = {0, 0, 0};
        float height = 0.0f;           // foot to crown
        float stem_r = 0.0f, crown_r = 0.0f;
    };
    void strike_shapes(const float p[3], float radius, double now, std::vector<StrikeShape>& out) const;
    // It is seen to be struck, that way: it whips. A blow that does something is `strike`.
    void knock(uint32_t id, float push_x, float push_z);
    // A blow at one: what it knocks off, and whether that was the last of it.
    struct Strike {
        int   gives = 0;               // of its species' item; 0: not there, or already gone
        int   blows = 0;               // taken so far, this one included
        int   strikes = 0;             // to strip it
        bool  gone = false;            // stripped: not drawn again until it regrows (if ever)
        float pos[3] = {0, 0, 0};      // its foot
        float height = 0.0f;           // foot to crown, metres
    };
    // (push_x, push_z): the way the blow drove it, for its shake; zero
    // shakes it towards +x.
    struct Knock { uint32_t id; float dx, dz; };   // a unit direction
    // The saplings struck since the last call, for whoever draws them.
    std::vector<Knock> take_knocks() { std::vector<Knock> k; k.swap(knocks_); return k; }
    Strike strike(uint32_t id, double now, float push_x = 0.0f, float push_z = 0.0f);
    int blows_taken(uint32_t id) const;
    bool ripe(uint32_t id, double now) const;
    // When a picked plant bears again (game seconds); 0 if it is ripe.
    double ripe_at(uint32_t id) const;

    // For the foliage bake: tops[hz * 32 + hx] over the 0.5 m columns from
    // (sx0, sz0) (half-metre units) set past any ground where a plant stands.
    void clear_tops(int sx0, int sz0, float* tops) const;

    const Species& species(int s) const { return species_[size_t(s)]; }
    int species_count() const { return int(species_.size()); }
    const std::vector<worldgen::ForageInstance>& plants() const { return plants_; }
    bool nearest(const float p[3], bool ripe_only, double now, worldgen::ForageInstance& out) const;

    // The picks: ids and game times, binary, under the world's field id.
    bool save(const char* path, uint64_t field_id, std::string& error) const;
    bool load(const char* path, uint64_t field_id, std::string& error);
    void forget_picks() { picked_.clear(); struck_.clear(); touched_.everything(); }
    // What has been done to one: picked (or stripped) and when, or struck so often.
    // False for one nobody has touched. And one as the host has it.
    struct Done { bool picked = false; double when = 0.0; int blows = 0; };
    bool done(uint32_t id, Done& d) const;
    void put(uint32_t id, const Done& d);
    void all_done(std::vector<uint64_t>& ids) const;
    Touched& touched() { return touched_; }

    size_t tiles() const { return tiles_.size(); }
    size_t picked_count() const { return picked_.size(); }
    // The sea floor's species (sea_beds.h): they follow layer 10's in `species`.
    const std::vector<SeaSpecies>& sea() const { return sea_; }
    int sea_species(int k) const { return land_ + k; }
    bool at_sea(int s) const { return s >= land_ && s < int(species_.size()); }
    // Whose a plant's id is (-1: nobody's), and the middle of its cell: known
    // of an id alone, whether or not its tile is here.
    int species_of(uint32_t id) const;
    bool cell_of(uint32_t id, float at[2]) const;
    bool struck_kind(int s) const { return s >= 0 && s < int(species_.size()) && species_[size_t(s)].strikes > 0; }
    bool settled() const { return settled_; }
    // How big one stands: its model's scale, and what it is to the player.
    float scale_of(const worldgen::ForageInstance& f) const;
    Form form_of(const worldgen::ForageInstance& f) const {
        return f.species < species_.size() ? species_[f.species].form : Form::Plant;
    }

private:
    struct TileKey {
        int x, z;
        bool operator==(const TileKey& o) const { return x == o.x && z == o.z; }
    };
    struct TileKeyHash {
        size_t operator()(const TileKey& k) const {
            return std::hash<long long>()((static_cast<long long>(k.x) << 32) ^ (k.z & 0xFFFFFFFFll));
        }
    };
    bool load_config(const char* path, std::string& error);
    void worker();
    void rebuild();
    float pick_height(const worldgen::ForageInstance& f) const;

    bool ready_ = false;
    std::vector<Species> species_;
    std::vector<SeaSpecies> sea_;
    int land_ = 0;                  // how many of species_ are layer 10's
    const worldgen::SeedWorld* world_ = nullptr;
    const worldgen::WorldParams* wp_ = nullptr;
    const worldgen::ArchetypeTable* table_ = nullptr;

    std::unordered_map<TileKey, std::vector<worldgen::ForageInstance>, TileKeyHash> tiles_;
    std::vector<worldgen::ForageInstance> plants_;
    std::unordered_map<uint32_t, double> picked_;   // id -> game seconds picked (or stripped)
    std::unordered_map<uint32_t, int> struck_;      // id -> blows a sapling has taken, until stripped
    Touched touched_;
    static const size_t kMaxKnocks = 64;
    std::vector<Knock> knocks_;
    StreamSet round_;
    bool settled_ = false;

    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::deque<TileKey> queue_;
    std::unordered_set<TileKey, TileKeyHash> in_flight_;
    std::vector<std::pair<TileKey, std::vector<worldgen::ForageInstance> > > done_;
    std::vector<std::thread> threads_;
    bool stop_ = false;
};

}  // namespace engine

#endif
