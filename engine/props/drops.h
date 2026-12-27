// ---------------------------------------------------------------------------
// An item lying on the ground (ADR-009 decision 12b).
//
// NOTHING IN THIS ENGINE HAD EVER PUT ONE THERE. Everything the player picks
// up is picked from its own system by its own path -- a forage plant, a cave
// mushroom, a round of a felled trunk -- and a creature at zero health drops
// nothing because there is no code that could make it. This is that code,
// built once and shared: a felled log billeted into firewood leaves these,
// and so will a destroyed building piece (its full refund has to go
// somewhere, and a tree can flatten a roof with nobody near).
//
// A DROP IS A BUNDLE, drawn the same whatever made it: wood is wood whether
// it came off a trunk or out of a wall. One procedural model, instanced on
// the TERRAIN's root signature after the rocks, as the mushrooms and the
// forage are, tinted per item.
//
// MERGED ON SPAWN, which is the feature and not an optimisation: a wall of
// forty panels coming down must not leave forty bodies. A new bundle within
// `merge_m` of one of the same item joins its count. gaps.md already
// records that every piece of every felled tree keeps a body for ever, and
// a drop layer that repeated that would be worse, because buildings come
// down all at once.
//
// NOTHING TICKS. A drop is gone `despawn_days` game days after it was made,
// compared against the clock when it is looked at -- the forage's regrowth
// rule and the weather's. And its body goes once it has come to rest
// (`settle_s`, or Jolt putting it to sleep): what is left is a pose, a
// count and a draw.
// ---------------------------------------------------------------------------
#ifndef ENGINE_PROPS_DROPS_H
#define ENGINE_PROPS_DROPS_H

#include "engine/physics/physics_world.h"
#include "engine/player/items.h"

#include <array>
#include <unordered_map>
#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace engine {

class PhysicsWorld;

struct DropGpu {
    float pos[3];
    float scale;
    float rot[4];      // quaternion
    float tint[3];     // the bundle's colour, linear
    float fade;        // 1 whole, 0 gone
    // MOTION VECTORS (motion.hlsli): where it was LAST frame -- a drop in
    // flight, a gore chunk, a bundle popping in (Drops::prepare remembers
    // each by id).
    float prev_pos[3];
    float prev_scale;
    float prev_rot[4];
};
static_assert(sizeof(DropGpu) == 80, "DropInst in drops.hlsl");

class Drops {
public:
    static const UINT kFrames = 2;
    static const UINT kMaxDrawn = 4096;
    static constexpr float kDrawDist = 90.0f;      // metres, flat
    // The static capsule's radius, as a share of `size`.
    static constexpr float kBodyRadius = 0.22f;
    // What the aim ray has to pass within. Generous on purpose and SIZED
    // WITH THE BUNDLE: a fixed radius means a big drop is no easier to
    // aim at than a small one, which is the opposite of what the eye
    // expects.
    float pick_radius() const { return 0.25f + tune_.size * 0.6f; }

    // WHAT IT LOOKS LIKE ON THE GROUND. A Bundle is the heap of three logs
    // every drop used to be, and MERGES with its neighbours into one pile.
    // A Branch is one loose stick -- what a punch knocks off a sapling --
    // worth what it says (one wood), and never merged: three blows leave
    // three branches lying there, not a pile. No collider either: a stick
    // underfoot is not something to bump into.
    // ADR-018 decision 2 adds two shapes an ITEM can ask for (items.json
    // `drop_shape`): a Haunch, a joint of meat on a bone, and a Fleece, a
    // lumpy tuft. Neither merges in flight; at rest they merge as a bundle
    // does, and have no static collider (a joint of meat underfoot is not
    // a thing to trip on).
    // ADR-018 decision 6 adds GIBS: a burst body's chunks, drawn and
    // thrown by this layer because it already does both, and never picked
    // up, caught, merged or saved -- a gib is a moment, not a thing.
    enum class Shape : uint8_t { Bundle = 0, Branch = 1, Haunch = 2, Fleece = 3,
                                 GibMeat = 4, GibBone = 5, GibFleece = 6, Grave = 7, Lump = 8,
                                 GibPebble = 9, Held = 10 };
    static const int kShapes = 11;
    // HELD (docs/adr-027): a thing THROWN from the hand, lying there as its
    // own held mesh -- drawn by the character renderer, not here (main.cpp's
    // publish_creatures), its hull the item's (set_held_body). It is the
    // player's own: never merged, never despawned, never caught. E takes
    // it, and coming near it does if its row says so (`auto_pickup`).
    static constexpr float kBranchLength = 1.1f;   // metres
    static constexpr float kHaunchSize = 0.36f;    // metres, end to end
    static constexpr float kFleeceSize = 0.34f;    // metres across
    static constexpr float kLumpSize = 0.28f;      // a chunk of ore, metres across
    // A thrown drop is AIRBORNE while it has touched nothing for this long:
    // what the touch catch asks (ADR-018 decision 3).
    static constexpr float kAirborneGap = 0.1f;
    // A grave's model is in metres at 1; drawn this much bigger, so the
    // headstone (1.07 m) stands clear of a meadow 60 cm deep.
    static constexpr float kGraveScale = 1.25f;

    // What sent a drop on its way to the player: what is said and trained
    // when it arrives is the caller's, by this.
    enum class PullBy : uint8_t { Reach = 0, Key = 1, Catch = 2, Thrown = 3 };

    struct Drop {
        uint32_t id = 0;
        std::string item;             // an id in game/data/items.json
        int   count = 0;
        float pos[3] = {0, 0, 0};
        float rot[4] = {0, 0, 0, 1};
        double spawn_s = 0.0;         // the game clock, for despawn
        Shape shape = Shape::Bundle;
        uint32_t body = 0;            // its static collider (a bundle's only)
        float fade = 1.0f;
        bool  going = false;          // despawning: fading out, then gone
        // THROWN (ADR-018 decision 1): a dynamic body until it settles.
        bool  flying = false;
        float air_t = 0.0f;           // seconds since thrown
        float still_t = 0.0f;         // ... under settle_speed this long
        float free_t = 1e9f;          // ... touching nothing this long
        // On the GROUND this frame, as physics has it (a thing flying is not,
        // nor one against a trunk): what presses the grass.
        bool  grounded = false;
        float prev[3] = {0, 0, 0};    // last frame's pos: the catch is swept
        // A GIB (ADR-018): its own size and colour, and a life in seconds.
        bool  gib = false;
        float size = 0.0f;            // metres across; 0 the shape's own
        bool  own_tint = false;
        float tint[3] = {1, 1, 1};    // linear
        float age = 0.0f, life = 0.0f;
        // A PEBBLE's two ends (throw_gib's `rest_life` and `max_travel`):
        // gone this long after it has come to rest, or as soon as it is
        // further than `max_travel` from where it was thrown -- down a
        // slope, a shaft or the sea. Off at their defaults.
        float rest_life = -1.0f, rest_t = 0.0f, max_travel = 0.0f;
        float origin[3] = {0, 0, 0};
        float pop = 1.0f;             // 0 just set down, 1 settled (kPopS)
        // A GRAVE (Shape::Grave): everything a character carried when they
        // died, where they fell (Valheim's tombstone). It is a drop in that
        // it lies on the ground, is saved with the world and is taken with
        // E -- and in nothing else: it never merges, never despawns, is
        // never thrown, caught or shoved. `item` is empty and `count` the
        // number of things in it.
        std::vector<player::Carried> contents;
        std::string owner;            // the character's name
        int   thrower = 0;            // set_thrower
        // AN ARROW: it sticks at whatever angle it meets a thing, stays this many
        // seconds and fades. Nobody can take it, and it is not saved.
        float stays_s = 0.0f, stood_s = 0.0f;
        // A HELD thing's: burning (a torch), and whether its blow is spent.
        bool  lit = false;
        float wear = 0.0f;            // Slot::wear, kept through the air
        bool  struck = false;
        float fly_v[3] = {0, 0, 0};   // its velocity last frame, untouched in the air
        // POINT FIRST (a spear): on its own path with no body, its point's
        // way this frame (tip0 to tip, `swept` if it went anywhere), and
        // whether it has stuck in something.
        bool  point = false, swept = false, stuck = false;
        float tip0[3] = {0, 0, 0}, tip[3] = {0, 0, 0};
        int   unheld = 0;             // looks in a row that found nothing under it
        // ON ITS WAY INTO THE BAG (pull): no body, nothing collides with it,
        // and nothing else in this layer sees it -- it cannot be aimed at,
        // merged into, caught, shoved or despawned until it arrives.
        bool  pulled = false;
        int   puller = 0;                            // which player
        PullBy by = PullBy::Reach;
        float pull_t = 0.0f, pull_s = 0.0f;          // seconds in, and in all
        float pull_from[3] = {0, 0, 0};              // its middle as it set off
        float shrink = 1.0f;          // drawn at this share of its size
    };
    // Still on the flight it was thrown on: nothing touched yet.
    static bool untouched(const Drop& d) { return d.flying && d.free_t >= 1e8f; }

    // The ground under a point, marched down through the EDITED field
    // (Renderer::ground_below), so a bundle dropped over a dug pit lands on
    // the pit's floor. Unset: a drop keeps the y it was given.
    using GroundFn = std::function<float(float x, float z, float from_y)>;
    void set_ground(const GroundFn& g) { ground_ = g; }

    bool init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12RootSignature* mesh_root,
              std::string& error);
    bool ready() const { return ready_; }
    void set_physics(PhysicsWorld* p) { physics_ = p; }
    void set_tuning(const player::DropTuning& t) { tune_ = t; }
    const player::DropTuning& tuning() const { return tune_; }
    // The colour a bundle of this item is drawn in; anything not named here
    // takes the default. Set from the item table at startup.
    void set_tint(const std::string& item, const float srgb[3]);
    // Its shape there (items.json `drop_shape`); anything not named is a bundle.
    void set_shape(const std::string& item, Shape shape);
    // A BUNDLE OF THIS ITEM WEARS PHOTOGRAPHED WOOD: the CC0 bark scan on
    // its logs' sides and the grain scan, with rings, on their cut ends --
    // the scan library's row `scan_row`, retinted to the item's own colour.
    // Anything not named, or no row (no packs fetched), keeps the flat tint.
    void set_scanned(const std::string& item) {
        for (const std::string& s : scanned_) if (s == item) return;   // set again on every F12
        scanned_.push_back(item);
    }
    void set_scan_row(int row) { scan_row_ = row; }
    static constexpr const char* kBarkScan = "Bark012";
    static constexpr const char* kGrainScan = "Wood059";
    // A NEW BUNDLE POPS IN: it is set down at 80% of its size and swells
    // past full and back over kPopS, so it reads as revealed rather than
    // as appearing -- and a pile topped up by another bundle gives a
    // smaller nudge of the same.
    static constexpr float kPopS = 0.35f;
    // A still never ticks update(): show every bundle as it ends up.
    void finish_pops() { for (Drop& d : d_) d.pop = 1.0f; }
    Shape shape_of(const std::string& item) const;
    // What a HELD item is to physics: its hulls about the middle the drop's
    // pose is of (its centre of mass), its mass, its density for the sea, and
    // how it lands.
    // `reach`: from its middle to its point (+Y of the mesh).
    void set_held_body(const std::string& item, const std::vector<PhysicsWorld::HullPart>& hulls, float mass, float kg_m3,
                       float reach, float friction, float bounce);
    float held_reach(const std::string& item) const;
    void set_held_stays(const std::string& item, float s) { held_[item].stays = s; }
    static const size_t kMaxSpent = 40;     // arrows standing about; past it the oldest goes
    // Its shape swept through the world (PhysicsWorld::shape_sweep): the arc's.
    float held_sweep(const std::string& item, const float from[3], const float rot[4], const float dir[3], float len);
    // THROWS it point first from `pos`, the point swept from `hand` on the
    // first frame, so a wall at arm's length is not passed through.
    uint32_t throw_point(const std::string& item, const float hand[3], const float pos[3], const float vel[3], double game_s);
    void note_look(uint32_t id, bool held);   // counts Drop::unheld
    // THROWS it from the hand. 0 if there is no physics or no such body.
    uint32_t throw_held(const std::string& item, const float pos[3], const float rot[4], const float vel[3],
                        const float spin[3], bool lit, double game_s);
    // How worn a thrown thing is: as it left the hand, and as it lands.
    void set_wear(uint32_t id, float w) { for (Drop& d : d_) if (d.id == id) d.wear = w; }
    void douse(uint32_t id) { for (Drop& d : d_) if (d.id == id) d.lit = false; }
    // It has struck something that is not a body in the physics world (a
    // creature): its blow is spent and it falls away from it.
    void spend_blow(uint32_t id);
    // A resting HELD thing falls again: what it lay on has gone.
    void wake_held(uint32_t id);
    // The least distance between two segments.
    static float path_distance(const float a0[3], const float a1[3], const float b0[3], const float b1[3]);

    // Puts one on the ground. `vel` may be null. Merges into a bundle of
    // the same item within merge_m; returns the drop's id either way.
    uint32_t add(const std::string& item, int count, const float pos[3], double game_s,
                 Shape shape = Shape::Bundle);
    // THROWS one out of something (ADR-018 decision 1): a dynamic body at
    // `pos`, the item's own shape, flying at `vel` and turning at `spin`.
    // Never merged until it has come to rest. With no physics it is set
    // down as `add` sets one down.
    uint32_t throw_out(const std::string& item, int count, const float pos[3], const float vel[3],
                       const float spin[3], double game_s);
    // A GIB (ADR-018 decision 6): a chunk of a burst body -- 0 meat, 1
    // bone, 2 fleece, 3 a pebble (what a pick knocks out of the ground) --
    // `size` metres across in `srgb`, thrown like loot and gone `life_s`
    // seconds later at the most. `rest_life` >= 0 ends it that long after
    // it comes to rest, and `max_travel` > 0 as soon as it is that far
    // from `pos`. Past `max_gibs` the oldest goes.
    uint32_t throw_gib(int kind, float size, const float srgb[3], const float pos[3], const float vel[3],
                       const float spin[3], float life_s, float rest_life = -1.0f, float max_travel = 0.0f);
    // Pebbles alive (not fading): what --survival-test B7 counts, and how
    // the ones that went ended -- at rest, too far, or out of life.
    size_t pebbles() const;
    struct PebbleEnds { int rested = 0, too_far = 0, aged = 0; };
    const PebbleEnds& pebble_ends() const { return pebble_ends_; }
    void set_max_gibs(int n) { max_gibs_ = n > 0 ? n : 1; }
    // A grave at `pos` (set down on the ground under it) holding `contents`.
    uint32_t add_grave(const std::string& owner, const std::vector<player::Carried>& contents,
                       const float pos[3], double game_s);
    // What a grave holds (empty if `id` is not one). take_grave empties it
    // and removes it; put_back returns what did not fit into the bag, and
    // the grave stays while it holds anything.
    std::vector<player::Carried> grave_contents(uint32_t id) const;
    void set_grave_contents(uint32_t id, const std::vector<player::Carried>& contents);
    size_t graves() const;
    size_t gibs() const;
    // A BLAST (ADR-018): every drop lying within `radius` of `c` -- which
    // has no body -- is thrown again, outward at `speed` and up at `lift`,
    // both falling to nothing at the edge. Flying drops have bodies, which
    // PhysicsWorld::blast shoves. Returns how many were thrown.
    int shove(const float c[3], float radius, float speed, float lift);
    // Physics poses, settling, despawn. `game_s` is Survival's clock.
    void update(float dt, double game_s);
    // The touch catch: every AIRBORNE drop older than the grace whose path
    // this frame passed within `radius` (plus its own) of the segment a-b --
    // the player's capsule. The caller gives and takes.
    struct Catch { uint32_t id = 0; std::string item; int count = 0; };
    void catches(const float a[3], const float b[3], float radius, std::vector<Catch>& out) const;
    // PICK-UP REACH (docs/adr-019-skills.md decision 7): every drop whose
    // SURFACE is within `reach` of the SURFACE of the capsule a-b of radius
    // `body_r` (the player's body), resting or flying past the catch grace
    // -- and never a grave, a gib or one fading out. Every other drop is
    // something an action put on the ground, which is the whole of the rule.
    // Surface to surface, not axis to middle: a bundle has a solid collider,
    // so the body cannot get within half a metre of its middle at all, and
    // measured from the axis a 0.5 m reach could never take one.
    void within(const float a[3], const float b[3], float body_r, float reach, std::vector<Catch>& out) const;
    // How far a drop reaches from its middle, for the test above.
    float extent_of(const Drop& d) const;
    // THE PICK-UP CUE: every drop pick-up reach would take (within's rule,
    // without the radius) lying within `reach` of `from`, nearest first, at
    // most `max`: its id and the middle of it, where the cue rises from.
    // A drop still in the air has no cue: it is about to be somewhere else.
    struct Cue { uint32_t id = 0; float pos[3] = {0, 0, 0}; float radius = 0.0f; float d2 = 0.0f; };
    void cues(const float from[3], float reach, size_t max, std::vector<Cue>& out) const;
    // Every drop within's rule would take, wherever it is.
    static bool reachable(const Drop& d) {
        return !d.going && !d.pulled && !d.gib && d.stays_s <= 0.0f && d.shape != Shape::Grave && !d.item.empty() && d.count > 0;
    }
    // THE PULL: a drop picked up FLIES to the player and goes into the bag
    // when it reaches the middle of them. `want` of it (<= 0: all) sets off
    // and the rest stays lying; its collider goes at once. Returns the id of
    // what is flying, 0 if it cannot. The path is from where it lay to where
    // the player is NOW, by its share of a fixed time, so it starts gently,
    // speeds up, and arrives however fast they run.
    uint32_t pull(uint32_t id, int want, const float target[3], PullBy by, int player = 1);
    struct Arrival { int player = 1; uint32_t id = 0; std::string item; int count = 0; PullBy by = PullBy::Reach; bool held = false; float wear = 0.0f; };
    // Moves every one towards `target`; those that got there are in `out`,
    // still in the list: the caller takes them, or lets them fall. One left
    // over kPullLost behind (the player was moved, not running) falls where
    // it is.
    // One whose player is not among `targets` any more falls too.
    struct Target { int player = 1; float at[3] = {0, 0, 0}; };
    void pulls(float dt, const std::vector<Target>& targets, std::vector<Arrival>& out);
    static constexpr float kPullLost = 15.0f;
    // It FALLS after all, a real body again: from where it is, or put down
    // just clear of a body of radius `body_r` standing at `target`.
    void let_fall(uint32_t id, const float* target = nullptr, float body_r = 0.0f);
    void let_all_fall(int player);
    // Whose it is to take back by coming near (`auto_pickup`): who threw it. 0,
    // as after a load, is anybody's.
    void set_thrower(uint32_t id, int player);
    size_t pulling() const;
    size_t flying() const;
    void clear();

    // The bundle nearest along the ray from `eye`, within `reach` of `hand`
    // and nearer than `occluder` metres of ray (the terrain it meets).
    struct Pick {
        uint32_t id = 0;
        std::string item;
        int count = 0;
        float dist = 0.0f;
        bool branch = false;          // Shape::Branch: a loose stick, not a pile
        bool held = false;            // Shape::Held: thrown from a hand
        bool grave = false;           // Shape::Grave: `count` things, `owner`'s
        std::string owner;
    };
    bool aim(const float eye[3], const float dir[3], const float hand[3], float reach,
             float occluder, Pick& out) const;
    // Takes up to `want` from a drop (the rest stays lying there); returns
    // how many it gave. `want` <= 0 means all of it.
    int take(uint32_t id, int want);

    void prepare(UINT frame, const float cam[3], const float view_proj[16]);
    // The terrain's root signature, constants, shadow CBV and table bound.
    void record(ID3D12GraphicsCommandList* cmd, UINT frame);

    const std::vector<Drop>& drops() const { return d_; }
    size_t drawn() const { return drawn_; }
    // Anchored to the field id, like the edits and the felled trees.
    bool save(const char* path, uint64_t field_id, std::string& error) const;
    bool load(const char* path, uint64_t field_id, std::string& error, bool& mismatch);

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    // `mat`: 0 the item's tint, 1 bone, 2 fleece, 3 meat, 4 stone, 5 earth,
    // 6 a log's BARK, 7 its CUT END and 8 ORE -- dark stone flecked with
    // the item's tint (drops.hlsl). `uv` is in metres on
    // the surface -- along and around a log's side, across its cut end --
    // and `ax` the log's own axis, the frame a scan's normal map is in.
    struct Vertex { float pos[3]; float nrm[3]; float mat; float uv[2]; float ax[3]; };
    struct Tint { std::string item; float rgb[3]; };
    struct ShapeOf { std::string item; Shape shape; };
    struct HeldBody {
        std::vector<PhysicsWorld::HullPart> hulls;
        float mass = 1.0f, kg_m3 = 600.0f, reach = 0.0f, friction = 0.65f, bounce = 0.12f;
        int   sweep = -1;    // PhysicsWorld::keep_sweep_shape's
        float stays = 0.0f;  // seconds it stays where it hit, an arrow; 0 for ever
    };

    void build_model(std::vector<Vertex>& v, std::vector<uint32_t>& idx);
    void build_branch(std::vector<Vertex>& v, std::vector<uint32_t>& idx);
    void build_haunch(std::vector<Vertex>& v, std::vector<uint32_t>& idx);
    void build_fleece(std::vector<Vertex>& v, std::vector<uint32_t>& idx);
    void build_gib(int kind, std::vector<Vertex>& v, std::vector<uint32_t>& idx);
    void build_grave(std::vector<Vertex>& v, std::vector<uint32_t>& idx);
    void build_lump(std::vector<Vertex>& v, std::vector<uint32_t>& idx);
    float scale_for(const Drop& d) const { return d.size > 0.0f ? d.size : scale_of(d.shape); }
    void set_middle(Drop& d, const float c[3]) const;   // moves it so its middle is at `c`
    const float* tint_of(const std::string& item) const;
    float scale_of(Shape s) const;
    float radius_of(Shape s) const;      // about its middle, metres
    void centre_of(const Drop& d, float c[3]) const;
    void add_body(Drop& d);
    void add_flying_body(Drop& d, const float vel[3], const float spin[3]);
    void settle(size_t i);               // may remove d_[i]
    void fly_point(Drop& d, float dt);
    void come_loose(Drop& d, const float vel[3], const float spin[3]);   // a body from here on

    bool ready_ = false;
    PhysicsWorld* physics_ = nullptr;
    GroundFn ground_;
    player::DropTuning tune_;
    std::vector<Drop> d_;
    // Each drop's transform as last drawn, by id: its motion vectors' last frame.
    std::unordered_map<uint32_t, std::array<float, 8>> prev_xf_;
    std::vector<Tint> tints_;
    std::vector<ShapeOf> shapes_;
    std::vector<std::string> scanned_;
    std::unordered_map<std::string, HeldBody> held_;
    int scan_row_ = -1;
    int max_gibs_ = 160;
    PebbleEnds pebble_ends_;
    // Per shape: its index range, its hull (unit scale, the drawn
    // vertices thinned), and its middle in unit space.
    uint32_t first_[kShapes] = {}, count_[kShapes] = {};
    std::vector<float> hull_[kShapes];
    float mid_[kShapes][3] = {};
    uint32_t next_id_ = 1;
    size_t drawn_ = 0;

    ComPtr<ID3D12Resource> vb_, ib_, inst_[kFrames];
    DropGpu* inst_cpu_[kFrames] = {};
    D3D12_VERTEX_BUFFER_VIEW vbv_ = {};
    D3D12_INDEX_BUFFER_VIEW ibv_ = {};
    ComPtr<ID3D12PipelineState> pso_;
    // Per frame, per shape: instances drawn, one range after another.
    UINT counts_[kFrames][kShapes] = {};
};

}  // namespace engine

#endif  // ENGINE_PROPS_DROPS_H
