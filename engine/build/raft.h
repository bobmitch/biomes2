// ---------------------------------------------------------------------------
// The raft: the first thing that crosses water (docs/adr-023-raft.md).
//
// A raft is a piece TYPE (pieces.json `raft`, kind `raft`, placement
// `water`) -- so the build menu, the recipe, the ghost, the station rule
// and the draw are the build layer's own -- and a VESSEL once placed, which
// is this class. Not a Structures piece: the build cell, the merged
// collider, the BVH, the surface cache, the navmesh and the grass all
// assume a piece never moves, and a raft moves every frame.
//
// ITS PHYSICS IS ITS OWN AND HAS NO JOLT BODY. A heading, a horizontal
// velocity and a yaw rate, integrated against forces in substeps of at most
// 1/60 s: the sail (its share of the area times the APPARENT wind squared
// times how well a square sail takes that wind -- all of it from astern,
// none within `dead_deg` of the wind's eye), windage, the rudder sculled as
// a paddle, and quadratic drag fore and aft and much heavier abeam. Heave,
// pitch and roll are springs towards the plane fitted to the water at five
// points of the hull, and the tilt is CLAMPED -- which is what "it never
// capsizes" is, by construction.
//
// It touches the world through four callbacks, so this file knows nothing
// of the renderer and the guard can drive it on a world of its own: the
// water's surface over a point (ww_sea_at: the swimmer's sea, waves
// included, dug water calm), the wind at a point (the weather's mean times
// the gust field there), whether a point is rock (the EDITED field), and
// the ground under a point.
//
// RAMMING is a hull point where the water is shallower than the draft: its
// closing speed past `ram_safe_ms` is damage, and the velocity into it is
// taken away. An EMPTY raft holds its place and only bobs (decision 18).
// ---------------------------------------------------------------------------
#ifndef ENGINE_BUILD_RAFT_H
#define ENGINE_BUILD_RAFT_H

#include "engine/build/piece_table.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace engine {
namespace build {

struct Raft {
    uint32_t id = 0;
    int   type = -1;            // the raft's base type (its sail stowed)
    float pos[3] = {0, 0, 0};   // the waterline's middle
    float yaw = 0.0f;           // forward is (sin yaw, cos yaw); +yaw turns LEFT
    float pitch = 0.0f, roll = 0.0f;   // radians about the model's x and z
    float vel[2] = {0, 0};      // world x and z, m/s
    float vy = 0.0f, pitch_rate = 0.0f, roll_rate = 0.0f, yaw_rate = 0.0f;
    float health = 0.0f;
    // THE LADDER (decision 9): -1 paddle back, 0 stop, 1 paddle forward,
    // 2 reefed, 3 half, 4 full. Stop and the paddles are the sail stowed.
    int   ladder = 0;
    float tiller = 0.0f;        // -1 port .. 1 starboard, this frame
    bool  sinking = false;
    float sink_t = 0.0f;
    float ram_cd = 0.0f;
    int   contacts = 0;         // hull points aground, last step
    // What the last step saw, for the HUD and the reports.
    float wind[2] = {0, 0};     // the air at the raft, m/s
    float drive = 0.0f;         // the sail's push along the heading, N
    float water_y = 0.0f;       // the fitted water's height at the middle
    int sail() const { return ladder >= 2 ? ladder - 1 : 0; }
};

class Rafts {
public:
    static const int kLadderMin = -1, kLadderMax = 4;
    using WaterFn = std::function<float(float x, float z)>;
    using WindFn = std::function<void(float x, float z, float out[2])>;
    using SolidFn = std::function<bool(float x, float y, float z)>;
    using GroundFn = std::function<float(float x, float z, float from_y)>;

    void init(const PieceTable* t) { table_ = t; }
    void set_world(const WaterFn& water, const WindFn& wind, const SolidFn& solid, const GroundFn& ground) {
        water_ = water; wind_ = wind; solid_ = solid; ground_ = ground;
    }
    bool ready() const { return table_ && water_ && wind_ && solid_; }
    // The lowest ground that counts as DRY to step onto: still water plus
    // the beach's run-up (the swash), set by the caller as the sea changes.
    void set_dry_level(float y) { dry_level_ = y; }

    // A raft of `type` (any of its four sail types: the base is kept)
    // floating at `pos` heading `yaw`, at full health. Returns its id.
    uint32_t add(int type, const float pos[3], float yaw);
    bool remove(uint32_t id);
    void clear();
    Raft* find(uint32_t id);
    const Raft* find(uint32_t id) const;
    const std::vector<Raft>& list() const { return rafts_; }
    const PieceDef& def(const Raft& r) const { return (*table_)[r.type]; }
    // The type drawn for its sail level.
    int draw_type(const Raft& r) const;

    // THE PASSENGER: one, the player.
    uint32_t aboard() const { return aboard_; }
    void board(uint32_t id);
    void leave() { aboard_ = 0; }
    // The tiller held this frame (-1 port .. 1 starboard), and one step of
    // the ladder (W +1, S -1).
    void steer(float tiller);
    void step_ladder(int by);

    // A frame. Substeps itself at 1/60 s or less.
    void step(float dt);
    // A blow (a creature's, decision 12): true if it sank it.
    bool damage(uint32_t id, float dmg);

    // What happened, drained by the caller.
    struct Ram { uint32_t id = 0; float speed = 0.0f, damage = 0.0f; float at[3] = {0, 0, 0}; };
    std::vector<Ram>& rams() { return rams_; }
    // A raft that began to sink with someone aboard: they are thrown off.
    std::vector<uint32_t>& thrown() { return thrown_; }
    // A raft that has gone under for good.
    struct Sunk { uint32_t id = 0; float pos[3] = {0, 0, 0}; };
    std::vector<Sunk>& sunk() { return sunk_; }

    // Its pose, and points on it.
    void rotation(const Raft& r, float q[4]) const;
    void to_world(const Raft& r, const float m[3], float w[3]) const;
    void seat(const Raft& r, float out[3]) const;
    // The HULL's box (the logs and the deck, not the mast) in model space.
    void hull_box(const Raft& r, float lo[3], float hi[3]) const;
    // The nearest raft whose hull a ray from `o` along unit `d` meets
    // within `maxd`: its id and the distance; 0 for none.
    uint32_t ray(const float o[3], const float d[3], float maxd, float& t) const;
    // How far a point is from a raft's hull box.
    float hull_distance(const Raft& r, const float p[3]) const;
    // Where to step off: the nearest DRY ground within `leave_m` of the
    // hull, with room to stand. False if there is none.
    bool step_off_point(const Raft& r, float out[3]) const;

    // Saved with the world (decision 13), types by id.
    bool save(const std::string& path, uint64_t field_id, std::string& err) const;
    bool load(const std::string& path, uint64_t field_id, std::string& err);

private:
    void step_one(Raft& r, float dt);
    int  count_aground(const Raft& r, float water_mid) const;

    const PieceTable* table_ = nullptr;
    WaterFn water_;
    WindFn wind_;
    SolidFn solid_;
    GroundFn ground_;
    std::vector<Raft> rafts_;
    uint32_t next_id_ = 1;
    uint32_t aboard_ = 0;
    float dry_level_ = -1e30f;
    std::vector<Ram> rams_;
    std::vector<uint32_t> thrown_;
    std::vector<Sunk> sunk_;
};

}  // namespace build
}  // namespace engine

#endif
