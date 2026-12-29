// ---------------------------------------------------------------------------
// THE WORLD AS THE GAME KNOWS IT, with nothing about drawing it (ADR-036
// phase 3): the generated ground and what players have dug out of it, the
// trees and rocks that stand on it, the plants to pick, what lies on the
// ground, and the weather. The renderer held all of this until now, which is
// why there could be no server.
//
// THE RULE IS THE BUILD'S: this and everything it includes compile without
// D3D12 or windows.h, into the `game_world` library that server.exe links on
// Linux too. The renderer includes this; this never includes the renderer.
// What is drawn from the world is told of a change through on_edit and
// on_edits_loaded, and reads the rest.
//
// One world, one main thread: everything here is that thread's unless it
// says otherwise. The placement workers are inside the fields.
//
// Still the client's, and for a later step: the bushes a swing breaks
// (Undergrowth) and the caves' mushrooms.
// ---------------------------------------------------------------------------
#ifndef ENGINE_GAME_WORLD_H
#define ENGINE_GAME_WORLD_H

#include "engine/props/drops.h"
#include "engine/props/forage.h"
#include "engine/rocks/rock_field.h"
#include "engine/svdag/brick_store.h"
#include "engine/trees/tree_field.h"
#include "engine/world/seed_ground.h"
#include "engine/world/touched.h"
#include "engine/world/weather.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <shared_mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace engine {

// How far GameWorld::original_depth will search: its table of lattice
// offsets is built out to this. Equal to player::kDigDepthMax, the most a
// tool's `dig.depth_m` may be (main.cpp asserts it).
constexpr float kOriginalDepthMax = 16.0f;

class GameWorld {
public:
    GameWorld() = default;
    ~GameWorld();
    GameWorld(const GameWorld&) = delete;
    GameWorld& operator=(const GameWorld&) = delete;

    // Builds the seed and starts the placement workers. Reads
    // worldgen/data/archetypes.json, so from the repository root.
    bool open(uint64_t seed, std::string& error, int tree_threads = 3, int rock_threads = 2);
    // Joins every worker. Whatever else reads the world stops first.
    void shutdown();

    // The generated ground, which nothing changes.
    const SeedGround& ground() const { return ground_; }

    // Told on the main thread, after the write: the box a dig changed, and
    // that a load replaced every edit.
    using EditFn = std::function<void(const float lo[3], const float hi[3])>;
    void on_edit(EditFn f) { on_edit_ = std::move(f); }
    void on_edits_loaded(std::function<void()> f) { on_edits_loaded_ = std::move(f); }

    // The edit overlay. Whoever writes it holds edits_lock() for the write;
    // a worker that reads it takes it shared (render/sky_access.h).
    BrickStore& edits() { return edits_; }
    const BrickStore& edits() const { return edits_; }
    std::shared_mutex& edits_lock() { return edits_mutex_; }

    // Which trees stand (layer 8, less what has been felled), and layer 9's
    // rocks. `set_rocks(false)` is --no-rocks: none stream in at all.
    TreeField& tree_field() { return tree_field_; }
    RockField& rock_field() { return rock_field_; }
    void set_rocks(bool on) { rocks_on_ = on; }
    bool rocks_on() const { return rocks_on_; }
    // Layer 10's plants to pick (--no-forage), ripe by the game clock below.
    Forage& forage() { return forage_; }
    void set_forage(bool on) { forage_on_ = on; }
    bool forage_on() const { return forage_on_; }
    // Items lying on the ground (ADR-009 decision 12b).
    Drops& drops() { return drops_; }
    const Drops& drops() const { return drops_; }

    // Trees, rocks and plants are kept round EVERYBODY in the world as well as round
    // whoever asks: out to kPeopleReach, which is what can be touched there.
    using People = std::vector<std::array<float, 2> >;
    static constexpr float kPeopleReach = 192.0f;
    void keep_round(const People& p) { people_ = p; }
    // Tiles round (x, z) and everybody, a call a frame; `wait` until they are
    // all in. A radius of 0: round everybody alone.
    void stream_rocks(float x, float z, float radius, bool wait);
    void stream_trees(float x, float z, float radius, bool wait);
    void stream_forage(float x, float z, float radius, bool wait, const Forage::BoxFn& on_new = Forage::BoxFn());
    // Trees the player dug out from under drop straight down to the new
    // ground under their trunk -- not physics, they stay upright and
    // choppable. Rocks the same way, from the support under their whole
    // footprint: a rock drops by the LEAST ground lost under its middle and
    // eight points round it, so an outcrop undercut on one side stays where
    // it is. `time` is the frame's clock; `settle` lands them at once.
    void settle_on_ground(float time, bool settle);

    // The game's clock, game seconds since day 1 at 00:00 (world_clock.h):
    // what the plants ripen by.
    void   set_game_time(double s) { game_time_ = s; }
    double game_time() const { return game_time_; }

    // The weather (weather.h): the wind every swaying thing shares and the sea
    // it raises. Automatic unless overridden; the storm dial runs from 0, calm,
    // to 1, a gale. update_weather(t) is called with the frame's clock.
    Weather& weather() { return weather_; }
    const Weather& weather() const { return weather_; }
    void  update_weather(double t);
    const WeatherState& weather_state() const { return weather_now_; }
    double weather_time() const { return weather_t_; }
    void  set_sea_state(float s) { weather_.set_storm(s < 0.0f ? 0.0f : (s > 1.0f ? 1.0f : s)); }
    float sea_state() const { return weather_now_.storm; }
    const WwSea& sea() const { return sea_; }
    const WwSwash& swash() const { return swash_; }
    // Rain fixed by --rain <0..1>, or negative: the weather's.
    void  set_rain(float k) { rain_override_ = k; }
    float rain_override() const { return rain_override_; }
    // The rain that is FALLING, drawn or not: what the game's rules ask, so
    // turning the clouds or the drops off does not keep a fire dry.
    float rain_falling() const {
        const float k = rain_override_ >= 0.0f ? rain_override_ : weather_now_.rain;
        return k > 1.0f ? 1.0f : k;
    }

    // The ripe plant the camera's ray is on, within `reach` of `hand`, in
    // front of whatever terrain the ray meets.
    bool aim_forage(const float eye[3], const float dir[3], const float hand[3], float reach, Forage::Hit& out) const;
    // The STRUCK kind (a sapling) the ray meets, in front of the terrain.
    bool aim_forage_strike(const float eye[3], const float dir[3], const float hand[3], float reach,
                           Forage::Hit& out) const;

    bool dig(float x, float y, float z, float radius, float strength,
             unsigned char material);
    // A dig worked out on a WORKER: the plan (the gather, the field, the
    // roof test -- 0.2 s for a 90 m crater) off the main thread, and the
    // write, which is the cheap half, on it. False if one is in flight.
    // `finish_async_dig` applies it once it is ready (or waits for it, with
    // `wait`) and returns true on the frame it lands -- the caller then tells
    // whatever is not listening (the navmesh) from last_dig_box.
    // Every other write of the store waits for a plan in flight: dig() and
    // load_edits() finish it first, so edits stay in order.
    bool dig_async(float x, float y, float z, float radius, float strength, unsigned char material);
    bool finish_async_dig(bool wait = false);
    bool dig_in_flight() const { return async_dig_.joinable(); }
    // A crater PLANNED BEFORE IT IS NEEDED (ADR-015 decision 7: the breach is
    // prepared when the boss is summoned and committed when it dies, so the
    // kill only pays the write). `prepare_dig` is dig_async with the plan
    // HELD: finish_async_dig(false) will not apply it. `commit_prepared_dig`
    // releases it, and it lands on the next finish_async_dig. The plan is a
    // CACHE and never a promise: anything that writes the store meanwhile --
    // dig(), load_edits() -- makes it stale, so they DISCARD a held plan
    // rather than land it (a crater arriving because the player swung a
    // pick would be worse than a slow one), and commit then returns false
    // and the caller digs afresh. False from prepare if a dig is in flight.
    bool prepare_dig(float x, float y, float z, float radius, float strength, unsigned char material);
    bool commit_prepared_dig();
    bool dig_prepared() const { return async_hold_; }
    uint64_t prepared_discarded() const { return held_discarded_; }
    double async_dig_ms() const { return async_ms_; }         // the plan, on its worker
    double async_apply_ms() const { return async_apply_ms_; } // the write, on the main thread
    // EVERY DIG THAT WROTE ANYTHING, in the order it was written, since they were last
    // taken: what everybody else has to do to their ground, in that order. True if
    // it is more than that (a load, or nobody has asked for a long time): then what
    // the bricks are like now is all there is to go by.
    struct DigOp { float at[3] = {0, 0, 0}, radius = 0.0f, strength = 0.0f; unsigned char material = 0; };
    bool take_digs(std::vector<DigOp>& out);
    // A brick as the host has it (null: none), and whoever draws or stands on it told.
    void put_brick(const BrickKey& k, const Brick* b);
    // Bumped by every dig that wrote anything, sync or not.
    uint64_t dig_serial() const { return dig_serial_; }
    // The world box the last dig that wrote anything actually changed:
    // what was written plus a voxel, not the sphere (a crater's sphere is
    // mostly sky). The navmesh and anything else told after a dig wants it.
    // All that has been dug since it was last asked: false if nothing. For ONE asker.
    bool take_dug_box(float lo[3], float hi[3]) {
        if (!dug_any_) return false;
        for (int k = 0; k < 3; ++k) { lo[k] = dug_lo_[k]; hi[k] = dug_hi_[k]; }
        dug_any_ = false;
        return true;
    }
    void last_dig_box(float lo[3], float hi[3]) const {
        for (int k = 0; k < 3; ++k) { lo[k] = last_dig_lo_[k]; hi[k] = last_dig_hi_[k]; }
    }

    // The terrain as LOD 0 meshes it, on the CPU: the player's value at each
    // lattice corner where one is stored, else the field at the 0.5 m voxel,
    // trilinear between. Away from any edit it is the field itself.
    float edited_density(float x, float y, float z) const;
    // Where a ray first enters the terrain (edits included), within `reach`
    // metres. False if it starts inside rock or meets nothing.
    bool aim_terrain(const float from[3], const float dir[3], float reach,
                     float hit[3], float& dist) const;
    // A dig aimed along a ray: carve a sphere of `radius` centred on the
    // nearest SOLID lattice point half a voxel past where the ray enters the
    // ground, so even the smallest dig always removes rock. `voxels` is how
    // many lattice points it wrote.
    struct AimedDig {
        bool  hit = false, dug = false;
        float dist = 0.0f;
        float hit_pos[3] = {0, 0, 0};
        float centre[3] = {0, 0, 0};
        size_t voxels = 0;
        double ms = 0.0;      // the CPU time the aim and the edit took
    };
    // `fill` is the same aim the other way: the sphere becomes rock rather
    // than air, centred on the nearest AIR lattice point just short of the
    // surface, so a hole can be put back. `edit_sphere` has always written
    // both (min(old, d - r) for a dig, the reverse for a fill); until the
    // jackhammer (ADR-009 decision 13) nothing called the fill.
    AimedDig dig_aimed(const float from[3], const float dir[3], float reach, float radius,
                       bool fill = false);
    // dig_aimed's AIM alone: the hit and the lattice point it would centre
    // on (`centre`), with nothing written -- so a caller can refuse first.
    AimedDig dig_target(const float from[3], const float dir[3], float reach, bool fill = false) const;
    // How far the lattice point at `centre` is from the nearest ORIGINAL
    // air -- a lattice point the GENERATED field calls air, edits ignored --
    // in any direction, searched out to `limit` metres (at most
    // kOriginalDepthMax). Returns a value over `limit` if there is none
    // within it. A point the field already calls air is 0. The depth limit
    // a pick digs to (ToolStats::dig_depth_m): the player's own digging
    // never moves it, so a tunnel cannot extend its own reach. EXACT
    // within 2 m and on a coarsening grid beyond (1 m, then 2 m), leaning
    // towards the shorter answer: about half a metre either way at depth.
    // Remembered by lattice point.
    float original_depth(const float centre[3], float limit) const;
private:
    float original_depth_search(int cx, int cy, int cz, float limit) const;
    // What original_depth has found, by lattice point: a depth (found), or
    // that there was none within `depth` (not found).
    struct DepthMemo { float depth = 0.0f; bool found = false; };
    mutable std::unordered_map<uint64_t, DepthMemo> depth_memo_;
public:
    // The first ground at or below `from_y` on the vertical through (x, z),
    // edits included; `from_y` itself if there is none within 200 m.
    float ground_below(float x, float z, float from_y, bool with_edits = true) const;


    // Persistence. Saving writes only the voxels the player actually edited.
    bool save_edits(const char* path, std::string& error) const;
    bool load_edits(const char* path, std::string& error, bool& field_mismatch);

private:
    float last_dig_lo_[3] = {0.0f, 0.0f, 0.0f}, last_dig_hi_[3] = {0.0f, 0.0f, 0.0f};
    float dug_lo_[3] = {0.0f, 0.0f, 0.0f}, dug_hi_[3] = {0.0f, 0.0f, 0.0f};
    bool dug_any_ = false;
    uint64_t dig_serial_ = 0;
    std::thread async_dig_;
    std::atomic<bool> async_ready_{false};
    bool async_hold_ = false;          // prepare_dig: planned, not to be applied yet
    uint64_t held_discarded_ = 0;      // held plans a write made stale
    bool async_ok_ = false;
    double async_ms_ = 0.0, async_apply_ms_ = 0.0;
    BrickStore::SpherePlan async_plan_;
    std::function<void(const int*, size_t, float*)> edit_base(bool background = false) const;
    std::function<float(float, float, float, float)> edit_air_above() const;
    void dig_done(const DigOp& d, const float lo[3], const float hi[3]);
    void told(const float lo[3], const float hi[3]);
    std::vector<DigOp> digs_;
    bool digs_lost_ = false;
    DigOp async_op_;
    void settle_rocks(float dt, bool settle);

    SeedGround ground_;
    BrickStore edits_;
    std::shared_mutex edits_mutex_;
    EditFn on_edit_;
    People people_;
    std::vector<StreamAt> stream_round(float x, float z, float radius) const;
    std::function<void()> on_edits_loaded_;

    TreeField tree_field_;
    RockField rock_field_;
    Forage    forage_;
    Drops     drops_;
    bool      rocks_on_ = true, forage_on_ = true;
    double    game_time_ = 14.0 * 3600.0;

    Weather      weather_;
    WeatherState weather_now_;
    WwSea        sea_ = {};
    WwSwash      swash_ = {};
    double       weather_t_ = -1.0;
    float        rain_override_ = -1.0f;

    // Trees and rocks on ground that has been dug: where each stood, and
    // where it is going.
    struct TreeSink {
        float orig = 0.0f;     // the generated base
        float target = 0.0f;   // the ground under the trunk now
        float y = 0.0f, v = 0.0f;
        float x = 0.0f, z = 0.0f;
        uint64_t gen = 0;      // the edit generation `target` was found for
    };
    std::unordered_map<uint32_t, TreeSink> tree_sink_;
    uint64_t sink_gen_seen_ = ~0ull;
    unsigned long long sink_field_seen_ = ~0ull;
    float sink_time_ = -1.0f;
    struct RockSink {
        float target = 0.0f;   // metres it must drop
        float drop = 0.0f, v = 0.0f;
        uint64_t gen = 0;
    };
    std::unordered_map<uint64_t, RockSink> rock_sink_;
    std::unordered_set<uint64_t> rock_still_;   // asked at rock_gen_seen_, and standing
    uint64_t rock_gen_seen_ = ~0ull;
    unsigned long long rock_field_seen_ = ~0ull;
};

}  // namespace engine

#endif  // ENGINE_GAME_WORLD_H
