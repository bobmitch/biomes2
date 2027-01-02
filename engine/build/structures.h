// ---------------------------------------------------------------------------
// What the player has built: the placed pieces, and the BUILD CELL that is
// the unit of everything about them.
// (docs/adr-009-materials-recipes-construction.md, decisions 5, 6, 7, 11.)
//
// Construction is its own layer. Not the brick store -- a wall would be
// destroyed a voxel at a time with no notion of the piece, a 12 cm panel is
// under the 0.5 m lattice, and the terrain mesher would remesh every
// structure -- and not the tree or rock streamers, which place things that
// are a pure function of a cell, where nothing about a building is
// derivable from the seed.
//
// THE CELL IS 8 m AND SERVES FIVE CONSUMERS, which is what makes it worth
// defining at all: the merged collision (one static mesh per cell, rebuilt
// when a piece in it changes), the instance range to draw, the box to
// re-answer when the voxelisation is asked, the navmesh's obstacle list,
// and the record granularity of a save. Small enough that rebuilding one
// on a change is cheap, big enough that a wall is not spread over hundreds.
//
// EVERY WRITE GOES THROUGH place / remove / damage, which mark the cell
// dirty and bump a generation. Nothing else may touch the map. That is the
// discipline that keeps the five in step, and it is cheap now and
// impossible to retrofit. What changes ABOUT one (health, fuel, meat) goes
// through `write`, which is what tells the other players (ADR-036).
//
// Collision is ONE STATIC MESH PER CELL, not a body per piece: a planar
// wall of forty panels is one shape. The pieces stay individual in the map,
// so destroying one is still a piece going away -- the merged shape is a
// derived artefact, the same relationship the mesher's chunk has with the
// field.
// ---------------------------------------------------------------------------
#ifndef ENGINE_BUILD_STRUCTURES_H
#define ENGINE_BUILD_STRUCTURES_H

#include "engine/build/piece_table.h"
#include "engine/player/items.h"
#include "engine/world/touched.h"

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine {

class PhysicsWorld;

namespace build {

// A piece's oriented box, inflated to the lattice (structures.cpp).
struct Obb;

struct Placed {
    uint32_t id = 0;        // stable, monotonic: the save identity
    uint16_t type = 0;      // into the PieceTable
    float pos[3] = {0, 0, 0};
    float rot[4] = {0, 0, 0, 1};
    float health = 0.0f;
    double placed_s = 0.0;  // game seconds
    // RESERVED (decision 11). Valheim's integrity falls with distance from
    // the ground along the connection graph and pieces below zero break;
    // adding the algorithm later is work, adding the FIELD later is a save
    // migration, and retrofitting the graph is worse -- so `place` records
    // its contacts from the first commit even though nothing reads them.
    uint32_t support = 0;
    bool grounded = false;             // it touches the ground itself
    std::vector<uint32_t> contacts;    // the pieces it was placed against
    // A FUELLED piece (PieceDef::fuelled, a campfire): the game time its
    // fuel runs out, and whether it is out now (tick_fuel keeps that
    // current). Unused by everything else.
    double burns_until = 0.0;
    bool out = false;
    // PUT OUT BY RAIN: the unburnt fuel is still in it, held as it was at
    // `doused_at` (game time), until somebody lights it again. Saved.
    bool doused = false;
    double doused_at = 0.0;
    float soak = 0.0f;       // 0..1, how far the rain has got; not saved
    // A COOKING piece (PieceDef::cooks, a spit, ADR-017 decision 6): per
    // slot the cook rule on it (-1 empty) and the seconds of play it has
    // cooked for -- over a LIT fire only, so a spit over a dead fire holds
    // its meat as it was. Saved.
    static const int kCookSlots = 4;
    int8_t cook_rule[kCookSlots] = {-1, -1, -1, -1};
    float  cook_t[kCookSlots] = {0, 0, 0, 0};
    bool   cook_lit = false;     // over a lit fire this frame (tick_cooking)
    // THE WORLD'S, not the player's (ADR-022 decision 7): a piece of a
    // prefab the world put up -- the hermit's hut. It takes no damage, the
    // hammer will not take it back and nothing refunds it, so a hut cannot
    // be stripped for free wood; a world-owned fire never burns down. Saved.
    bool   world = false;
    // WHAT IS IN A CHEST (PieceDef::stores), by slot: no item, an empty one. Shorter
    // than its slots, the rest are empty. Written by set_store alone. Saved.
    std::vector<player::Carried> store;
    // WHO HAS IT OPEN, a player's id, 0 nobody: nobody else may then reach into it. The
    // host's to say (server/host.h, `tend`), and never saved.
    int used_by = 0;
};

class BuildBvh;

class Structures {
public:
    static constexpr float kCell = 8.0f;           // metres, the build cell
    static constexpr float kPhysicsRadius = 64.0f; // cells with a body round the player
    static constexpr float kTouch = 0.12f;         // how close counts as touching
    // The least HALF extent a piece is voxelised with, on any axis: half
    // a 1 m lattice cell. See piece_obb -- decision 8 asked for a whole
    // cell and a whole cell marks the air a metre over a floor solid.
    static constexpr float kVoxelInflate = 0.25f;

    void init(const PieceTable* table, PhysicsWorld* physics) { table_ = table; physics_ = physics; }
    const PieceTable* table() const { return table_; }

    // --- the only three writers ------------------------------------------
    // `grounded` is the caller's: whether the piece touches the real,
    // EDITED ground. Only `Placement` knows -- it is the one thing here
    // that can ask the field -- and it already works it out for its own
    // support rule, so it is passed in rather than recomputed.
    uint32_t place(int type, const float pos[3], const float rot[4], double game_s,
                   bool grounded = false);
    bool remove(uint32_t id);
    // --- fuel (a campfire). NOT a generation change: a fire going out
    // moves nothing the navmesh, the near field or a body cares about, so
    // it bumps a counter of its own that the light sync also watches.
    static constexpr double kFuelDay = 86400.0;   // game seconds
    // Units of fuel left at `now`, fractional; 0 for an unfuelled piece.
    float fuel_left(uint32_t id, double now) const;
    // Puts up to `n` units in, as many as fit under the piece's max (whole
    // units); returns how many it took. Lights it again if it was out.
    int add_fuel(uint32_t id, double now, int n);
    // Rain puts a fire out, its fuel kept; false if it was not burning (or is
    // the world's, which never goes out). And lights a doused one again:
    // false if it was not doused.
    bool douse(uint32_t id, double now);
    bool relight(uint32_t id, double now);
    // One frame of rain on an exposed fire: `k` of the way to going out.
    // True once it is soaked through. k <= 0 dries it.
    bool soak_fire(uint32_t id, float k);
    // Is a burning source of heat (PieceDef::heat_m) in reach of this point?
    bool warm_at(const float p[3]) const;
    // Brings every fuelled piece's `out` up to `now`; true if any changed.
    bool tick_fuel(double now);
    uint64_t fuel_generation() const { return fuel_gen_; }
    // --- a chest (PieceDef::stores; what goes where is server/store.h's)
    // Not a generation change: nothing about the building has moved.
    bool set_store(uint32_t id, std::vector<player::Carried> store);
    bool set_used(uint32_t id, int player);
    // The chests whose middle is within `r` of `at`, nearest first.
    void stores_near(const float at[3], float r, std::vector<uint32_t>& out) const;

    // --- cooking (a spit, ADR-017 decision 6). Not a generation change
    // either: meat on a bar moves nothing else.
    // Whether a LIT fire (a fuelled piece not out) stands within the
    // piece's cook_fire_m of it, measured flat.
    bool cook_fire(const Placed& q) const;
    // Advances every cooking slot over a lit fire by `dt` seconds of play.
    void tick_cooking(float dt);
    // A slot's state: -1 empty, 0 cooking, 1 cooked, 2 burnt.
    int cook_stage(const Placed& q, int slot) const;
    // Puts `raw` (an item id the piece's cook block names) in its first
    // empty slot: the slot, or -1 (full, or not something it cooks).
    int cook_put(uint32_t id, const std::string& raw);
    // Takes the first FINISHED slot off (cooked or burnt): the item it now
    // is, or "" if nothing is done. Its slot empties.
    std::string cook_take(uint32_t id);
    // Every slot's item as it now is, and empties them: what a spit taken
    // down or destroyed leaves on the ground.
    std::vector<std::string> cook_spill(uint32_t id);
    // Returns true if it was destroyed by this. A world-owned piece takes
    // nothing.
    bool damage(uint32_t id, float hp);
    // Mark a piece the world's (see Placed::world). False if there is none.
    bool set_world_owned(uint32_t id);
    bool world_owned(uint32_t id) const;
    void clear();

    // Bodies for the cells near the player, dropped for the ones far off;
    // dirty cells remeshed. Called once a frame, like the trunks' sync.
    void update(const std::vector<std::array<float, 3> >& round);   // everyone's
    void update(const float player[3]) { update(std::vector<std::array<float, 3> >(1, std::array<float, 3>{{player[0], player[1], player[2]}})); }

    const std::vector<Placed>& pieces() const { return p_; }
    const Placed* find(uint32_t id) const;
    // What has changed about any of them, or come or gone. That a thing has cooked or
    // been rained on a little more is not in it: those run on by the clock.
    Touched& touched() { return touched_; }
    // One as the host has it, id and all, in place of what is here by that id.
    void put(const Placed& q);
    size_t cells() const { return cells_.size(); }
    size_t bodies() const;
    uint64_t generation() const { return gen_; }

    // --- what the world has to be told (decision 8, phase 3) --------------
    // THE LATTICE IS THE CONSUMERS', NOT THIS LAYER'S. The near field's
    // fill and the sky-access flood both evaluate the field AT integer
    // metres (`real_terrain_density(x, y, z, 1)`, `density(x, y, z)`), so
    // the cell a lattice point stands for is the one CENTRED on it,
    // [c - 0.5, c + 0.5). It is said here because the first version
    // answered for [c, c + 1) and nothing called it: half a metre of
    // silent offset in both consumers, which is the width of the thing
    // being voxelised.
    //
    // Conservative by construction: a piece's ORIENTED box is inflated in
    // its OWN frame to at least one cell across every axis thinner than
    // one, and the test is OVERLAP, never containment -- a 12 cm panel is
    // thinner than the lattice and a centre-inside test voxelises a hut
    // as nothing at all. A cell wrongly called solid darkens a little too
    // much; a cell wrongly called air leaks daylight into a sealed room
    // and lets a creature walk through the wall.
    bool solid_cell(int cx, int cy, int cz) const;
    // The same question over a block of the lattice at once, one byte a
    // point, x fastest. The candidates come from the BUILD CELLS the
    // block touches, so the cost is the pieces near it and not every
    // piece in the world -- which is what makes it usable by the near
    // field, whose fill asks 512 points of every 8 m block it scrolls in.
    void solid_block(const int v0[3], const int n[3], uint8_t* out) const;
    // Is any piece at all inside this world box? The cheap gate the
    // consumers ask first, off the cell grid alone.
    bool any_in_box(const float lo[3], const float hi[3]) const;
    // The highest point of any piece over each 1 m column of an 8 m
    // block, or -1e30 where there is none. The sky-access flood's
    // `open_above` needs it for the same reason it needs the edit
    // store's `column_top`: air over the terrain is open sky BY
    // CONSTRUCTION, and a roof is what makes that false.
    void column_tops(int x0, int z0, int n, float* out) const;
    // The same question over an n x n grid of `step` m cells from
    // (x0, z0), and BOTH ends of it: the lowest and highest y of anything
    // built over each cell, 1e30 / -1e30 where there is none. The foliage
    // bake needs the low end as well as the high, because "something is
    // standing here" and "something is four metres overhead" are
    // different answers for a meadow. x fastest.
    void column_span(float x0, float z0, float step, int n, float* lo, float* hi) const;
    // The pieces nearest a point, as ORIENTED BOXES, for the building's
    // own sky visibility (build_gi.h, ADR-009 phase 3's second
    // attempt). Their TRUE half extents: this is geometry, cast against
    // by rays, and nothing about the consumers' 1 m lattice applies --
    // which is the whole reason the lighting left that lattice. Nearest
    // centre first, at most `max`; returns how many were written.
    struct Box {
        float c[3];     // centre, world
        float h[3];     // half extents, in the piece's own frame
        float cs, sn;   // its yaw: every pose is one (decision 9c)
        // ITS PITCH, which only a roof has (ADR-010 decision 11): the box
        // is the piece's `gi_*`, so a roof reports its PLATE rather than
        // the wedge its AABB bounds. 1, 0 for every other kind.
        float cp, sn_p;
        // WHAT IT GIVES OFF, linear nits (ADR-010 decision 7, phase 6):
        // the piece's own `emissive`, zero for everything that does not
        // emit. An emitter is an ordinary box here -- it occludes like
        // any other -- and the field's rays simply come back carrying
        // this when it is the nearest box along them.
        float em[3];
        // WHAT IT PASSES ON (ADR-012 phase 5): the albedo of the bounce it
        // sends, LINEAR -- the receiver's is applied in the pixel shader,
        // as it always was. It is the MATERIAL's now and not the piece's
        // drawn colour (ADR-009 decision 11b): what a wall passes on is a
        // property of the timber, so a wall painted dark no longer throws
        // less light than the same wall painted pale.
        //
        // RGB, where it was one luminance, because the colour of a bounce
        // is the whole of what a material was wanted for here.
        float albedo[3];
        // Which piece it is, so a caller that keeps something per piece --
        // the surface cache keeps the mean of its texels -- can find it.
        uint32_t id;
        // WHICH OF THE PIECE'S GI PARTS this is (PieceDef::gi_parts), 0 for
        // a piece of one box. A part has its own yaw and pitch, so which
        // mesh face each of its slabs is depends on the part: the surface
        // cache keeps a slab map per part, not per type.
        uint32_t part;
    };
    // `total`, when given, is how many pieces were IN RANGE before `max`
    // cut the list -- a silent cap in the lighting layer has been wrong
    // three times out of three, so the caller reports when it binds.
    // One box of a piece, posed: the common tail of `boxes_near`, which a
    // piece with an opening calls four times (its frame).
    // `cy, sy` are the box's own x axis in the piece's frame, (cy, 0, sy),
    // and `cp, sp` its pitch; a part is a GiPart (piece_table.h).
    void fill_box(const Placed& q, const PieceDef& d, const float lc[3], const float lh[3],
                  float cy, float sy, float cp, float sp, uint32_t part, Box& b) const;
    // THE MOST GI BOXES ONE PIECE CONTRIBUTES. A window is four (two jambs,
    // a sill and a lintel: ADR-012 phase 4), a gable eight strips, a hip
    // or a valley four strips a triangle (piece_table.h's GiPart), and
    // everything else one.
    static const size_t kMaxParts = 8;
    // THIS PIECE'S OWN GI BOXES, posed, or 0 if the lighting never sees it
    // (`occludes_light`: that is what a glazed pane and a railing are).
    // Cut out of `boxes_near` so the BVH and the gather cannot disagree
    // about what the set of boxes IS.
    size_t piece_boxes(const Placed& q, Box out[kMaxParts]) const;
    size_t boxes_near(const float p[3], float radius, size_t max, Box* out,
                      size_t* total = nullptr) const;
    // EVERY GI BOX IN THE WORLD, IN A TREE (engine/build/build_bvh.h). The
    // surface cache's rays and the CPU's own casts both traverse it, so
    // the two agree on what a ray hits by construction. Rebuilt when this
    // map's generation moves -- lazily here, so no call site has to
    // remember, and explicitly from `build_world_changed` so the cost
    // lands where it can be seen.
    const BuildBvh& gi_bvh() const;
    void rebuild_gi_bvh() const;
    // The world-space hull triangles of every piece overlapping a box,
    // appended. The navmesh's worker rasterises them (nav_tile.cpp): a
    // box stamped as a solid prism would fill the air under a roof, and
    // the hull is already the drawn mesh (decision 7).
    void hull_triangles(const float lo[3], const float hi[3], std::vector<float>& verts,
                        std::vector<int>& tris) const;
    // The world boxes of every piece placed or taken away since this was
    // last drained, six floats each: what the navmesh, the near field,
    // the flood and the grass have to be told about. Drained once a
    // frame and handed to all four, the way a dig's box is. Past
    // kMaxChanged boxes they are merged into one -- a LOAD places ten
    // thousand pieces and nobody wants ten thousand tile rebuilds.
    static const size_t kMaxChanged = 64;
    void take_changed(std::vector<float>& out);

    // ANOTHER THREAD READING THE MAP holds this for its reads: the
    // sky-access flood's worker does, as it already holds the edit
    // store's own lock, and for the same reason -- the main thread may
    // be placing a piece while it reads. The three writers take it
    // exclusively themselves, so nothing at a call site has to remember.
    //
    // The queries above do NOT take it. They are the main thread's, and
    // the main thread is the writer; a lock inside them would also be
    // taken twice over (solid_cell calls solid_block), which a
    // shared_mutex does not promise to survive.
    std::shared_lock<std::shared_mutex> read_lock() const {
        return std::shared_lock<std::shared_mutex>(mu_);
    }

    // --- placement's questions --------------------------------------------
    // Does this pose overlap a placed piece by more than `slack`?
    bool overlaps(int type, const float pos[3], const float rot[4], float slack,
                  uint32_t ignore = 0) const;
    // The pieces this pose touches, and whether it reaches the ground.
    void touching(int type, const float pos[3], const float rot[4],
                  std::vector<uint32_t>& out) const;
    // The best station of `name` in reach of BOTH points, or 0; `level` is
    // what it offers.
    uint32_t station_for(const std::string& name, const float player[3], const float at[3],
                         int& level) const;
    // A station's own level, and what stands beside it (UpgradeDef). 0 for a piece
    // that is no station.
    int station_level(uint32_t id) const;
    // Every station in reach of ONE point, as (name, best level): what
    // the player can use right now. This is the crafting side of the same
    // question -- a recipe made at a bench only asks where the PLAYER is,
    // where a piece also asks where the piece would go -- and it is what
    // Survival::set_stations takes.
    void stations_near(const float player[3],
                       std::vector<std::pair<std::string, int> >& out) const;
    // The nearest piece along a ray, within `reach` of `hand`: the ray meets
    // the piece's own collision hull, never its box (a roof's box is the
    // air under it), and nothing nearer the eye than the hand's own place
    // along the ray, less kAimBehind, counts -- that is behind the player.
    bool aim(const float eye[3], const float dir[3], const float hand[3], float reach,
             uint32_t& out, float& dist) const;
    static constexpr float kAimBehind = 0.5f;
    // The nearest t in [tmin, tmax) where a ray meets piece q's hull.
    bool ray_hull(const Placed& q, const float eye[3], const float dir[3], float tmin, float tmax,
                  float& t_out) const;
    // Every piece's world box -- the broad phase `aim` tests -- that comes within
    // `reach` of `hand`: what the swing volume sweeps (main.cpp's swing_query).
    // `tris` is the piece's collision hull in the world, nine floats a
    // triangle: the box is only a broad phase (a roof's is the air under it).
    struct AimBox {
        uint32_t id = 0;
        float lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
        std::vector<float> tris;
    };
    void boxes_in_reach(const float hand[3], float reach, std::vector<AimBox>& out) const;

    bool save(const char* path, uint64_t field_id, std::string& error) const;
    bool load(const char* path, uint64_t field_id, std::string& error, bool& mismatch);

private:
    struct Cell {
        std::vector<uint32_t> ids;
        uint32_t body = 0;
        bool dirty = true;
    };
    static uint64_t key_of(int cx, int cy, int cz) {
        return (uint64_t(uint32_t(cx) & 0x1FFFFF) << 42) | (uint64_t(uint32_t(cy) & 0x1FFFFF) << 21) |
               uint64_t(uint32_t(cz) & 0x1FFFFF);
    }
    static void cell_of(const float p[3], int c[3]);
    // THE ONLY WAY TO ONE THAT CAN BE WRITTEN: whoever is to change a piece gets it
    // here, and that it changed is noted.
    Placed* write(uint32_t id);
    void insert(Placed q);
    Touched touched_;
    void dirty_at(const float p[3]);
    void rebuild(uint64_t key, Cell& c);
    void box_world(const Placed& q, float lo[3], float hi[3]) const;
    // The piece as an oriented box, inflated; and every piece whose build
    // cell meets a world box, once each.
    void piece_obb(const Placed& q, Obb& o) const;
    void gather(const float lo[3], const float hi[3], std::vector<uint32_t>& out) const;
    void note_change(const float lo[3], const float hi[3]);

    const PieceTable* table_ = nullptr;
    PhysicsWorld* physics_ = nullptr;
    std::vector<Placed> p_;
    std::unordered_map<uint32_t, size_t> at_;      // id -> index in p_
    std::unordered_map<uint64_t, Cell> cells_;
    std::vector<float> changed_;                   // 6 floats a box, since the last drain
    mutable std::shared_mutex mu_;                 // see read_lock()
    uint32_t next_id_ = 1;
    uint64_t gen_ = 1;
    // station_level's answers, as the map stood at `levels_gen_`.
    mutable std::unordered_map<uint32_t, int> levels_;
    mutable uint64_t levels_gen_ = 0;
    uint64_t fuel_gen_ = 1;
    // Held by pointer so this header does not have to include the tree's,
    // which includes this one.
    mutable std::unique_ptr<BuildBvh> bvh_;

public:
    Structures();
    ~Structures();
};

// Model point -> world, for a piece's pose.
void piece_point(const float pos[3], const float rot[4], const float local[3], float out[3]);
void piece_dir(const float rot[4], const float local[3], float out[3]);

}  // namespace build
}  // namespace engine

#endif
