// ---------------------------------------------------------------------------
// Jolt, fed by the readback ring.
//
// One static HeightFieldShape body per resident chunk, built from the heights
// the meshing kernel extracted, added when the readback lands and removed when
// the chunk is retired. The character is a CharacterVirtual on top of them.
//
// A heightfield cannot express an overhang -- a column has exactly one surface
// -- so the sphere in the trivial field is walked over rather than under. B5's
// MeshShape is where that stops being an approximation, and the chunk
// classification it needs is precisely "does this chunk need the expensive
// shape or will the cheap one do".
// ---------------------------------------------------------------------------
#ifndef ENGINE_PHYSICS_WORLD_H
#define ENGINE_PHYSICS_WORLD_H

#include "engine/physics/heft.h"
#include "engine/streaming/chunk_key.h"
#include "engine/render/water_wave.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemThreadPool.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <mutex>
#include <vector>
#include <memory>
#include <unordered_map>
#include <unordered_set>

namespace engine {

// Two object layers is all this needs: terrain that never moves and a
// character that does. B6's edits and B7's props arrive as more of the same.
namespace Layers {
static const JPH::ObjectLayer NON_MOVING = 0;
static const JPH::ObjectLayer MOVING = 1;
static const JPH::uint NUM_LAYERS = 2;
}  // namespace Layers

namespace BroadPhaseLayers {
static const JPH::BroadPhaseLayer NON_MOVING(0);
static const JPH::BroadPhaseLayer MOVING(1);
static const JPH::uint NUM_LAYERS = 2;
}  // namespace BroadPhaseLayers

// What the character is in. Wading is ground movement slowed by the water;
// swimming is buoyancy instead of ground.
enum class Medium { Dry, Wading, Swimming };

// The sea, as physics sees it. There is NO water body in Jolt: the sea is a
// function, and the character asks it each step. That keeps it out of the
// broadphase, out of the chunk bodies and -- the constraint that matters --
// out of residency: streamer.h never learns the sea exists, so --band-report
// keeps measuring the band against the terrain alone.
struct SeaParams {
    bool  on = false;
    float level = 0.0f;     // world y of still water
    float state = 0.0f;     // 0 calm .. 1 storm, the weather's dial (reports only)
    WwSea sea = {};         // the weather's sea (water_wave.h): what the swimmer floats on
    WwSwash swash = {};     // ...and the water running up the beach (ww_swash)
    float time = 0.0f;      // the SAME clock the frame's water draw is given
};

class PhysicsWorld {
public:
    // Declared here and defined in the .cpp, because unique_ptr<Impl> needs a
    // destructor where Impl is a complete type and Impl is deliberately not.
    PhysicsWorld();
    ~PhysicsWorld();

    // `bodies`: the most there may ever be, everything collided with included.
    bool init(std::string& error, int bodies = 4096);
    void shutdown();
    // Downward, m/s^2: a stylised fall, over twice the Earth's.
    static constexpr float kGravity = 22.0f;

    // A chunk's heights have arrived. Replaces any shape already standing for
    // that chunk, so a remesh at a new LOD swaps cleanly.
    void set_chunk(const ChunkKey& key, const float origin[3], float voxel,
                   const float* heights);
    // The chunk's real triangles, for one a heightfield cannot represent.
    // Replaces whatever shape it had, so an overhang chunk starts out filled
    // in solid and becomes correct four frames later.
    void set_chunk_mesh(const ChunkKey& key, const float* verts, unsigned nverts,
                        const unsigned* idx, unsigned nidx);

    void remove_chunk(const ChunkKey& key);

    // Props: trees. A handle is the body's index-and-sequence number, stable
    // for the body's life.
    //
    // A static capsule between two world points: a standing trunk, a stump.
    uint32_t add_static_capsule(const float a[3], const float b[3], float radius);
    // A felled tree, mid-fall: a trunk-thick capsule the whole tree's length
    // on the local axis, posed at (pos, rot) and already turning at `spin`
    // rad/s. It is TWO capsules, not one, and that is about mass rather than
    // shape: the bole [y0, y1] is solid wood at 650 kg/m^3, the part above
    // it -- branches, twigs and leaves, mostly air -- carries `crown_mass` of
    // the whole body's mass and no more. Drawn as one length of trunk either
    // way, since the two overlap by a radius and the hull is the same
    // cylinder. Modelled as ONE uniform capsule the crown weighed as much as
    // the trunk under it: the centre of mass sat at half the height instead
    // of a third, which is a slow fall and far too much angular momentum to
    // shed once the thing is on the ground.
    // `asleep` adds it without waking it, for a log loaded from a save.
    uint32_t add_log(const float pos[3], const float rot[4], float trunk_r, float y0, float y1,
                     float top, float crown_mass, const float spin[3], bool asleep);
    // A piece of a felled trunk -- half a log, a billet of firewood: one
    // dense capsule between two points in the body's OWN frame, since the
    // trunk's axis wanders and a piece from up the tree is not on the
    // model's centre line. Given a velocity as well as a spin, so a half
    // that breaks off a rolling log carries its motion.
    uint32_t add_piece(const float pos[3], const float rot[4], float radius, const float a[3],
                       const float b[3], const float vel[3], const float spin[3], bool asleep);
    // A clump of crown falling away from a felled tree: one light sphere,
    // temporary. Low density, because a crown is mostly air -- it should
    // tumble and settle, not bounce the log it came off.
    uint32_t add_debris(const float pos[3], const float rot[4], float radius, float density,
                        const float vel[3], const float spin[3]);
    // An item thrown on the ground (ADR-018 decision 1): a CONVEX HULL of
    // `n` points in the body's own frame, `mass` kilograms, thrown at `vel`
    // with `spin`. The same points the drop is drawn from, so what
    // collides is what is seen. Bouncier than a log and lightly damped:
    // a joint of meat flung out of a sheep should skip and tumble.
    // A dynamic body of several convex HULLS, each of its own density: a
    // thrown torch, whose thin haft and heavy head meet the ground apart and
    // whose middle is up near the head. The densities say how the mass is
    // spread; `mass` is what it comes to. `friction` is what it finds on the
    // GROUND: the terrain's bodies carry Jolt's default (kTerrainFriction),
    // and two frictions combine as the root of their product, so 0.8 asked
    // of a body alone was 0.4 underfoot.
    struct HullPart { std::vector<float> pts; float density = 600.0f; };
    static constexpr float kTerrainFriction = 0.2f;
    uint32_t add_compound(const std::vector<HullPart>& parts, const float pos[3], const float rot[4], float mass,
                          const float vel[3], const float spin[3], float friction, float bounce);
    // The same shape kept to be SWEPT, before there is a body: its middle from
    // `from` at turn `rot` along dir for len metres; how far to the first
    // static thing, -1 for none. `slot` from an earlier keep is made again.
    int   keep_sweep_shape(const std::vector<HullPart>& parts, int slot);
    float shape_sweep(int slot, const float from[3], const float rot[4], const float dir[3], float len) const;
    // Where such a body's middle (its centre of mass) is; false if no hull holds.
    static bool compound_middle(const std::vector<HullPart>& parts, float out[3]);
    uint32_t add_convex(const float* pts, unsigned n, const float pos[3], const float rot[4],
                        float mass, const float vel[3], const float spin[3]);
    // Rocks (layer 9): a static mesh shape built once per model, in the
    // model's own unit space, and static bodies that scale and place it.
    // add_prop_mesh returns the shape's index, or -1.
    int      add_prop_mesh(const float* verts, unsigned nverts, const unsigned* idx, unsigned nidx);
    uint32_t add_static_prop(int mesh, const float pos[3], const float rot[4], float scale);
    // One static body whose mesh is ITS OWN, in world coordinates: for
    // geometry that is built once and thrown away, where add_prop_mesh's
    // shape table -- which only ever grows, because the rocks' twelve
    // models are made at startup and never freed -- would leak a shape
    // every time. A construction cell (ADR-009 decision 7) is remeshed
    // whenever a piece in it changes, so it uses this and `remove_body`
    // takes the shape with the body.
    uint32_t add_static_mesh(const float* verts, unsigned nverts, const unsigned* idx, unsigned nidx);
    const std::string& prop_error() const { return prop_error_; }
    // A KINEMATIC BOX (a raft's hull, ADR-023): half extents, its middle
    // and rotation. The caller moves it every frame (move_kinematic): with
    // the frame's `dt` it is GIVEN SOMEWHERE TO BE, and the bodies' next steps
    // take it there with the velocity of the move, so what lies on it goes too;
    // with 0 it is put there at once with none. `remove_body` takes it away.
    uint32_t add_kinematic_box(const float half[3], const float pos[3], const float rot[4]);
    void     move_kinematic(uint32_t handle, const float pos[3], const float rot[4], float dt);
    void     remove_body(uint32_t handle);

    // A RAGDOLL (ADR-018 decision 5): a body per part -- a capsule along
    // the part's own local Y, or a sphere when `half` is 0 -- posed in the
    // WORLD as the creature died, each hung off its parent by a swing-twist
    // joint at `joint`, twisting about `twist`, its limits measured from
    // that pose. The parts never collide with each other (a sheep's legs
    // overlap at the hip, and parts pushing each other apart is a ragdoll
    // exploding); they collide with everything else. Built per death, in
    // the death pose, so no rest pose has to be authored. Returns a handle,
    // 0 on failure.
    struct RagdollPart {
        int   parent = -1;                // an earlier part; -1 the root
        float pos[3] = {0, 0, 0};         // the body's middle, world
        float rot[4] = {0, 0, 0, 1};      // ... its rotation: Y along the capsule
        float half = 0.0f;                // the capsule's half length less its caps
        float radius = 0.1f;
        float joint[3] = {0, 0, 0};       // where it hangs off its parent, world
        float twist[3] = {0, 1, 0};       // ... the axis it twists about
        float cone_deg = 45.0f, twist_deg = 20.0f;
    };
    uint32_t add_ragdoll(const RagdollPart* parts, int n, float density, const float vel[3]);
    void     remove_ragdoll(uint32_t handle);
    int      ragdoll_parts(uint32_t handle) const;
    bool     ragdoll_pose(uint32_t handle, int part, float pos[3], float rot[4]) const;
    // The fastest any part is going, linear m/s; and whether Jolt has put
    // every part to sleep.
    // `mean` is the MASS-WEIGHTED speed: a body has settled when it has,
    // whatever one light forearm is doing against its joint limit.
    float    ragdoll_speed(uint32_t handle, bool& asleep, int* fastest = nullptr, float* mean = nullptr) const;
    void     ragdoll_damping(uint32_t handle, float linear, float angular);
    // Stop every part dead and put it to sleep: told it has arrived, as a
    // log is (rest_body). It wakes again if something strikes it.
    void     ragdoll_sleep(uint32_t handle);
    float    ragdoll_mass(uint32_t handle) const;
    // A blow: `impulse` (N s) at `point`, on the part nearest it.
    void     ragdoll_impulse(uint32_t handle, const float point[3], const float impulse[3]);
    size_t   ragdolls() const;
    // A BLAST (ADR-018 decision 6): every dynamic body -- loot in the air,
    // logs, ragdolls, chunks -- whose centre of mass is within `radius` of
    // `c` is given `speed` m/s outward and `lift` m/s up, both falling to
    // nothing at the edge, as an impulse on its own mass (so a log and a
    // gib move alike, which is what "shoved, not hurt" means). Wakes what
    // it moves. Returns how many it moved.
    int      blast(const float c[3], float radius, float speed, float lift);
    // Where a body is: its shape origin and rotation. `active` false once
    // Jolt has put it to sleep, which is what "came to rest" means.
    bool     body_pose(uint32_t handle, float pos[3], float rot[4], bool& active) const;
    // How fast it is going, and how fast it is turning. A falling tree's
    // momentum is what it does to the tree it lands on.
    bool     body_velocity(uint32_t handle, float lin[3], float ang[3]) const;
    // ... and how fast one particular world point of it is moving: a tree
    // turning about its butt has a still base and a fast top.
    bool     body_point_velocity(uint32_t handle, const float p[3], float v[3]) const;
    void     set_body_velocity(uint32_t handle, const float lin[3], const float ang[3]);
    // The mass a blow at `point` pushing along `dir` actually meets: the
    // collision reduced mass, 1 / (1/m + (r x n) . I^-1 (r x n)) with r from
    // the body's centre of mass. It is NOT the body's mass, and for a long
    // turning thing it is not close to it -- a light crown eight metres off
    // the centre of a falling trunk meets a small fraction of the tree,
    // which is why a branch snaps instead of felling what it lands on, and
    // why pushing a log end-on meets the whole log. This is what "the
    // momentum it had at the point it hit" means for a body that is turning
    // as well as moving.
    // `Heft` is the same of a trunk that has NO body here, being moved by somebody else:
    // what add_log and add_piece would have made of it weighs.
    static Heft log_heft(float trunk_r, float y0, float y1, float top, float crown_mass);
    static Heft piece_heft(float radius, const float a[3], const float b[3]);
    bool     body_impact_mass(uint32_t handle, const float point[3], const float dir[3],
                              float& mass) const;
    // Drag, changed after the fact. A tree going over on its stump has
    // nothing damping its rotation and the damping a LOG wants would stop
    // it leaving the vertical at all; a log lying on the ground wants the
    // damping back.
    void     set_body_damping(uint32_t handle, float linear, float angular);
    // Stop it dead and put it to sleep. A capsule on a slope rolls for ever
    // whatever the damping -- gravity always wins the balance -- so a log
    // that has slowed to a creep is told it has arrived. It stays dynamic:
    // walk into it, chop it or split it and Jolt wakes it again.
    void     rest_body(uint32_t handle);

    // A HINGE between a dynamic body and an anchor, about `axis` through
    // `point` in world space. A felled tree needs one at its stump: left as
    // a free body it rotates about its own CENTRE OF MASS, which is halfway
    // up the trunk, so the butt swings out sideways the instant it is cut
    // and the whole thing reads as a kick rather than a topple. Hinged, it
    // is a pendulum about its base -- barely moving at first and
    // accelerating as it goes over, which is what a falling tree does.
    // Release it once the trunk is far enough over to slip off the stump.
    uint32_t add_hinge(uint32_t body, uint32_t anchor, const float point[3], const float axis[3]);
    void     remove_hinge(uint32_t handle);

    // Contacts, for the things that have to know the MOMENT they touched
    // something: a falling tree's canopy, which breaks off against the first
    // thing it meets. Only watched bodies are recorded -- with none watched
    // the listener returns on one atomic read, so a world with nothing in
    // the air pays nothing for this. A speculative contact (Jolt reports
    // one before the surfaces actually meet) is not a touch. The list is the
    // last step's and update() clears it.
    void watch_contacts(uint32_t handle, bool on);
    struct Touch {
        uint32_t body = 0;               // the watched body
        uint32_t other = 0;              // what it met
        bool     prop = false;           // ... a trunk, stump, rock or log; else terrain
        float    point[3] = {0, 0, 0};   // where, in world metres
    };
    const std::vector<Touch>& touches() const { return touches_; }
    // The same bodies, by what they were really IN CONTACT with over the last
    // step: touches() says when a contact BEGAN, so a thing lying or sliding
    // on the ground is in it once and never again. `on_ground`: something
    // under it (an upward normal) that is terrain, not a trunk or a rock.
    bool in_contact(uint32_t handle) const { return contact_now_.count(handle) != 0; }
    bool on_ground(uint32_t handle) const {
        const auto it = contact_now_.find(handle);
        return it != contact_now_.end() && it->second;
    }
    // The contact listener's way in: `up` is the normal's share up, off h1 onto h2.
    void note_contact_now(uint32_t h1, uint32_t h2, float up);
    // The contact listener's way in. Not for callers.
    bool watching_contacts() const { return watching_.load(std::memory_order_relaxed) != 0; }
    void note_contact(uint32_t h1, uint32_t h2, const float point[3]);

    // How hard the character may shove a dynamic body, in newtons. Jolt's
    // own default is 100 N, which will not move anything made of wood: a
    // 130 kg round of firewood needs about 380 N to roll and 1.1 kN to
    // slide. Set it every frame -- a nudge costs nothing, a heave costs
    // stamina, and main.cpp decides which the player is doing.
    void     set_push_strength(float newtons);
    // What the character is leaning on, as of the last update(): the
    // heaviest dynamic prop it is touching AND moving into, and how fast
    // that prop is actually going. `on` false when it is pushing nothing.
    struct Push {
        bool     on = false;
        uint32_t body = 0;
        float    mass = 0.0f;    // kg
        float    speed = 0.0f;   // m/s, what it is actually doing
    };
    const Push& push() const { return push_; }

    // A BUMP: walking into something loose hands it the character's
    // momentum. The sustained push above is a FORCE, which Jolt caps at
    // mMaxStrength * dt and the ground's friction cancels outright below
    // the breakaway threshold -- so walking into a log a hundred times did
    // exactly what walking into it once did. An impulse has no threshold:
    // it changes the log's velocity there and then and friction only
    // decelerates it afterwards, so every knock moves it something and the
    // distance goes as the SQUARE of how fast you came in. That quadratic
    // is the mechanic -- nudge it at a walk and almost nothing happens,
    // back off and charge it and it goes -- and it needs no new key, since
    // walking, jogging and sprinting are already three different speeds.
    //
    // `k` is the share of the character's momentum handed over; 1 is the
    // honest value, because Jolt's character stops dead against a wall and
    // loses all of its own.
    void set_bump_transfer(float k) { bump_transfer_ = k; }
    struct Bump {
        uint32_t body = 0;
        float    speed = 0.0f;    // closing speed along the contact, m/s
        float    impulse = 0.0f;  // N s handed over
        float    mass = 0.0f;     // kg of what took it
    };
    const std::vector<Bump>& bumps() const { return bumps_; }

    // A LOG ANOTHER MACHINE MOVES (docs/adr-036, server/logs.h): solid, going where it is
    // told (move_kinematic) and nowhere else, until it is given back to physics here. It is
    // in the water as any other is, and makes the same waves; the water does nothing to it.
    void set_led(uint32_t handle, bool on);
    bool led(uint32_t handle) const { return led_.count(handle) != 0; }
    // Put somewhere, going so fast.
    void put_body(uint32_t handle, const float pos[3], const float rot[4], const float lin[3], const float ang[3]);
    // N s, at a point of the world.
    void push_body(uint32_t handle, const float impulse[3], const float at[3]);
    // EVERYTHING LOOSE THE PLAYER IS AGAINST, as of the last step_player. `pressed`: they
    // walk into it or stand on it. One that is led feels nothing of that; `impulse` is what it
    // would have felt, for whoever moves it.
    struct Met {
        uint32_t body = 0;
        bool     pressed = false;
        float    impulse[3] = {0, 0, 0}, at[3] = {0, 0, 0};
    };
    const std::vector<Met>& met() const { return met_; }
    // Only a NEW contact bumps, and then not again for this long: a contact
    // that chatters on and off must not machine-gun the log, and leaning on
    // one must not be the same as walking into it over and over.
    static constexpr float kBumpCooldown = 0.35f;
    static constexpr float kBumpMinSpeed = 0.6f;   // slower is a lean, not a knock
    size_t   prop_count() const { return props_.size(); }
    // Any ray: metres to the first body, -1 for none; `prop` 1 if that body
    // is a prop (a trunk, a stump, a log) rather than terrain.
    float    probe_ray(const float from[3], const float dir[3], float len, int& prop) const;
    // A ray against what does not MOVE -- the terrain, trunks, rocks and
    // what is built: metres to the first static surface, -1 for none, and
    // its normal there. Where blood can be laid (docs/adr-018 phase 4): a
    // splat on a rolling log would float.
    float    static_ray(const float from[3], const float dir[3], float len, float n[3]) const;
    // The first thing of ANY kind a point going from a to b meets: how far
    // along, -1 for nothing; `n` its normal if it is static, else zero.
    float    point_ray(const float a[3], const float b[3], float n[3]) const;
    // ... and by a ball of radius r: how far its middle gets, -1 if all the way.
    float    static_sweep(const float from[3], const float dir[3], float len, float r) const;
    // The character's active contacts: how many, and how many are props.
    void     character_contacts(int& total, int& props) const;

    size_t body_count() const { return bodies_.size(); }
    size_t mesh_body_count() const { return mesh_bodies_; }

    // Place the character. Used once at the start and never again -- moving it
    // by hand afterwards would defeat the thing being measured.
    void place_character(float x, float y, float z);
    // Straight up at inVy. The only way to ask whether the UNDERSIDE of an
    // overhang is collision at all: walking cannot reach it.
    void launch_character(float vy);
    // HELD: the character is carried (a raft's passenger, ADR-023) -- put
    // at `feet` every step, dry, with no gravity and no water, until let go.
    void set_character_held(bool on, const float feet[3] = nullptr) {
        held_ = on;
        if (on && feet) for (int k = 0; k < 3; ++k) held_at_[k] = feet[k];
    }
    bool character_held() const { return held_; }
    // What the character stands on: the body's handle, 0 for none or not
    // supported. A raft's kinematic box is one (ADR-023).
    uint32_t character_ground_body() const;
    // CARRIED by what it stands on: moved by `d` without touching its
    // velocity, so a body walking on a moving raft keeps walking.
    void carry_character(const float d[3]);
    // A KNOCK (ADR-018): `v` m/s added to the player's own motion, its
    // horizontal part dying away over about a third of a second and its
    // vertical part a launch. What a blast does to whoever is standing in it.
    void knock_character(const float v[3]);

    // vx/vz is the desired horizontal velocity in metres per second. `swim`
    // is vertical intent in water, -1 dive to +1 surface; `jump` counts as +1
    // there, so one key gets you out of the water and over the lip.
    void update(float dt, float vx, float vz, bool jump, float swim = 0.0f);
    // THE TWO HALVES OF THAT, which the game and a server take apart (ADR-036
    // phase 3). The PLAYER is stepped by the frame, so walking never waits: it
    // meets bodies where their last step left them, and what it does to them --
    // the weight on them, the shove, the knock of walking into one -- is an
    // impulse, theirs at once and turned into motion by their next step. The
    // BODIES are stepped a fixed sixty times a second (server/fixed_step.h).
    void step_player(float dt, float vx, float vz, bool jump, float swim = 0.0f);
    // `left`: how long until the frame's moment, this step included, which is
    // how fast a kinematic body goes to be where it was told by then. 0: dt.
    void update_bodies(float dt, float left = 0.0f);
    // The water's clock for the next bodies' step (set_sea's is the frame's).
    void set_sea_time(float t) { sea_.time = t; }

    // WHERE A BODY IS DRAWN: the frame is `u` of the way from the bodies' last
    // step but one (0) to their last (1). One that did not move in the last
    // step, or has only just come, is where it is.
    void  set_between(float u) { between_ = u; }
    float between() const { return between_; }
    bool  body_drawn(uint32_t handle, float pos[3], float rot[4]) const;
    bool  ragdoll_drawn(uint32_t handle, int part, float pos[3], float rot[4]) const;

    // --- What floats (ADR-026 phase 0) ------------------------------------
    // Every DYNAMIC body -- felled logs and their pieces, the crown's
    // clumps, thrown drops and gibs, ragdoll parts -- is buoyed by the sea
    // each step: Jolt's exact submerged volume of the body's own shape
    // against the plane of the water's surface over its centre of mass (the
    // swimmer's sea, water_wave.h ww_sea_at_n, normal and all), at the
    // body's DENSITY. Without it they fell through the water as if it were
    // air. A body's density is its shape's mass over its volume unless
    // set_float_density says otherwise -- which drops need, since their
    // masses are nominal (a bundle of wood weighs 6 kg whatever its size),
    // and carcasses do, whose ragdoll parts are 1000 kg/m^3 of water.
    struct Buoyancy {
        bool  on = true;
        float water_kg_m3 = 1000.0f;
        float linear_drag = 0.5f;     // Jolt's quadratic drag factor in the water
        float angular_drag = 0.05f;
    };
    void set_buoyancy(const Buoyancy& b) { buoy_ = b; }
    const Buoyancy& buoyancy() const { return buoy_; }
    void set_float_density(uint32_t body, float kg_m3);
    void set_ragdoll_float_density(uint32_t ragdoll, float kg_m3);
    // Some of it was under the water at the last step. A body afloat must
    // not be put to sleep by a rest rule (felling, drops): the sea moves it.
    bool in_water(uint32_t body) const { return wet_.count(body) != 0; }
    // In the water AND lighter than it, by the density set_float_density
    // gave it: what the sea holds up. A stone that sank and lies on the bed
    // is in the water and not afloat -- which a contact test cannot say,
    // since Jolt reports a contact only as it BEGINS.
    bool afloat(uint32_t body) const {
        if (!in_water(body)) return false;
        std::unordered_map<uint32_t, float>::const_iterator d = float_density_.find(body);
        return d != float_density_.end() && d->second < buoy_.water_kg_m3;
    }
    size_t bodies_in_water() const { return wet_.size(); }
    // Going in and coming out: every body above, the player and every
    // walker, the step its submerged volume became non-zero or zero again.
    // Drained by the caller (take_water_events) -- splashes, rings and
    // sounds hang off these (ADR-026 phases 1-2). Capped, so a mode that
    // never drains them cannot grow it without bound.
    struct WaterEvent {
        enum Kind : uint8_t { Prop, RagdollPart, Player, Walker } kind = Prop;
        bool     enter = true;
        uint32_t id = 0;          // the prop's handle, the ragdoll's, the walker's; 0 the player
        float    pos[3] = {0, 0, 0};
        float    vel[3] = {0, 0, 0};
        float    mass = 0.0f;     // kg (the body's own; the player's character mass)
    };
    void take_water_events(std::vector<WaterEvent>& out) { out.swap(water_events_); water_events_.clear(); }
    // Everything in the water at the last step, for what it does TO the
    // water (ADR-026 phase 1: the wakes): where, how fast, its footprint's
    // half extents in x and z (a character's radius), how deep its lowest
    // point is under the surface, its mass. Characters included (the player
    // unless carried, every walker with any of it under).
    struct WaterBody {
        float pos[3] = {0, 0, 0};
        float vel[3] = {0, 0, 0};
        float half[2] = {0.3f, 0.3f};
        float depth = 0.0f;
        float mass = 0.0f;
        bool  character = false;
        uint64_t key = 0;   // who it is, as the wave callback's `self` (wave_key)
    };
    void water_bodies(std::vector<WaterBody>& out) const;

    // THE WAKES UNDER A BODY (ADR-026 phase 4): what the sea's wave layer
    // adds over a point -- height and slope -- leaving out what `self` pressed
    // into it, since nothing floats on its own dent. Unset, the sea alone.
    // `self` is wave_key's: a kind in the top 32 bits, an id under it.
    enum : uint32_t { kWaveProp = 1, kWaveRagdoll = 2, kWavePlayer = 3, kWaveWalker = 4, kWaveRaft = 5 };
    static uint64_t wave_key(uint32_t kind, uint32_t id) { return (uint64_t(kind) << 32) | id; }
    using WaveFn = std::function<bool(float x, float z, uint64_t self, float& h, float& dhdx, float& dhdz)>;
    void set_wave_fn(WaveFn fn) { wave_fn_ = std::move(fn); }
    // A HULL KEEPS THE SEA OUT: true where a point is inside a ship's hold
    // (build::Rafts::in_hold), so a body standing on her floorboards in a
    // swell higher than they are is dry, not wading. Unset, no ships.
    using DryFn = std::function<bool(float x, float y, float z)>;
    void set_dry_fn(DryFn fn) { dry_fn_ = std::move(fn); }

    // The sea. Set every frame, because time and sea state move.
    void set_sea(const SeaParams& s) { sea_ = s; }
    const SeaParams& sea() const { return sea_; }
    // The GENERATED terrain's column height. Water is a half-space -- every
    // bit of air under sea level is water -- and this only weights its waves:
    // the deep sea's trains by the generated depth, and the beach's swash
    // (water_wave.h ww_sea_at), as water.hlsl draws them.
    void set_column_height(std::function<float(float, float)> fn) {
        column_height_ = fn;
    }

    // Diagnostics: what physics actually has. A ray straight up, once
    // ignoring back faces and once not, and what kind of body it met; and
    // what kind of body stands for a chunk. "The capsule went through it"
    // has several causes and these tell them apart.
    struct UpProbe {
        bool  hit_front = false, hit_any = false;
        float dist_front = 0.0f, dist_any = 0.0f;
        int   lod = -1;        // of the body the any-face ray hit
        int   is_mesh = -1;    // 1 mesh shape, 0 heightfield
    };
    UpProbe probe_up(float x, float y, float z, float len) const;
    // 0: no body, 1: heightfield, 2: mesh shape.
    int chunk_shape(const ChunkKey& k) const;

    Medium medium() const { return player_.medium; }
    // World y of the water's surface over the character, last step. Only
    // meaningful when sea_present().
    float  water_surface() const { return player_.water_y; }
    bool   sea_present() const { return player_.sea_here; }
    // Metres of the character below the surface, 0 dry to 2.3 fully under.
    float  submersion() const { return player_.submerged; }

    // Buoyancy balances gravity at this depth of the feet below the surface,
    // which puts the eye (1.6 m above the feet) 0.25 m clear of still water.
    static constexpr float kFloatDepth = 1.35f;
    // Hysteresis on Swimming, so floating at kFloatDepth in a swell does not
    // flicker between swimming and wading every wave.
    static constexpr float kSwimEnter = 1.05f;
    static constexpr float kSwimLeave = 0.85f;
    // Horizontal speed in water as a fraction of the asked-for speed.
    static constexpr float kSwimSpeed = 0.5f;
    // DIVING (ADR-015 phase 7): once the head is under and the swimmer has
    // chosen to go down, the vertical is a free-diver's -- kDiveSpeed down
    // (Ctrl) or up (Space), and with neither the diver HOLDS its depth, on
    // the bottom or off it -- in place of the surface swimmer's buoyancy
    // spring and its 30 m/s^2 of thrust, which took a body down at ~4 m/s and
    // made depth cost no breath. Depth is what gates what lies at the bottom
    // (tin, under the drowned aqueducts), so it has to take time: 1 m/s, a
    // real free-diver's pace, puts an 11 m floor ~21 s of a 25 s breath away
    // there and back. It ends when the head is out again.
    static constexpr float kDiveSpeed = 1.0f;
    bool diving() const { return player_.diving; }

    // --- Creatures' bodies (ADR-007): the player's capsule and rules -- ground,
    // slopes, steps, buoyancy, swimming -- for as many as are near. Each is a
    // CharacterVirtual of its own; they and the player collide with each
    // other. step_walker moves one at once (ExtendedUpdate); update() then
    // steps the rest of the world.
    int    add_walker(float x, float y, float z);
    void   remove_walker(int id);
    void   place_walker(int id, float x, float y, float z);
    void   step_walker(int id, float dt, float vx, float vz, bool jump, float swim = 0.0f);
    bool   walker_position(int id, float out[3]) const;
    bool   walker_supported(int id) const;
    Medium walker_medium(int id) const;
    size_t walkers() const { return walker_state_.size(); }

    void  character_position(float out[3]) const;
    bool  character_grounded() const;
    bool  character_supported() const;   // on ground or on a steep slope
    // LOD of the chunk the character is standing on, or -1 for none. The
    // question "what is it actually standing on" is not answerable from the
    // position alone once several levels have bodies in the same place.
    int   character_ground_lod() const;
    float character_half_extent() const { return half_height_ + radius_; }
    float character_radius() const { return radius_; }
    float character_half_height() const { return half_height_; }
    // Head to heel. The navmesh is built for an agent of this height
    // (nav_tile.h), and a mesh that promises headroom the body does not
    // have is a mesh that lies: --build-test asserts the two agree.
    float character_height() const { return 2.0f * (half_height_ + radius_); }
    // CROUCHED, THE BODY IS SHORTER: the capsule is swapped for one
    // kCrouchHeight tall, feet where they were. Going down always succeeds;
    // standing back up succeeds only if the full body FITS where it is --
    // under a beam or an eave it stays crouched, which is what crouching
    // under something is. Returns the stance actually in force, which is
    // what the caller should believe.
    bool  set_character_crouched(bool crouched);
    bool  character_crouched() const { return crouched_; }
    // Head to heel AS IT STANDS NOW: character_height(), or the crouch's.
    float character_body_height() const { return crouched_ ? kCrouchHeight : character_height(); }
    static constexpr float kCrouchHeight = 1.20f;

    // One character's water and motion state between steps.
    struct BodyState {
        Medium medium = Medium::Dry;
        bool   sea_here = false;
        float  water_y = 0.0f;
        float  submerged = 0.0f;
        float  water_rate = 0.0f;   // m/s the surface rises along the path
        // Applied AFTER the on-ground branch, which zeroes any upward
        // velocity it finds. Setting the velocity directly from outside is
        // silently undone on the next step.
        float  pending_launch = 0.0f;
        float  knock[2] = {0.0f, 0.0f};   // knock_character's horizontal part, decaying
        bool   diving = false;            // under, by choice (kDiveSpeed)
        int    walker = 0;                // its walker id; 0 the player (water events)
    };

private:
    struct Impl;
    void step_body(void* character, BodyState& b, float dt, float vx, float vz, bool jump, float swim);
    std::unique_ptr<Impl> impl_;
    std::string prop_error_;   // why the last add_prop_mesh failed

    std::unordered_map<ChunkKey, JPH::BodyID, ChunkKeyHash> bodies_;
    std::unordered_map<uint32_t, JPH::BodyID> props_;
    size_t dynamic_props_ = 0;
    std::unordered_map<JPH::uint32, int> body_lod_;
    std::unordered_map<JPH::uint32, int> body_is_mesh_;
    size_t mesh_bodies_ = 0;
    BodyState player_;
    std::unordered_map<int, BodyState> walker_state_;
    int next_walker_ = 1;

    uint32_t  next_hinge_ = 0;
    Push      push_;
    std::vector<Bump>     bumps_;     // this frame's
    std::vector<uint32_t> contact_watch_;
    std::atomic<int>      watching_{0};   // read by every contact, on any thread
    mutable std::mutex    touch_mu_;      // Jolt calls back from its job threads
    std::vector<Touch>    touches_;
    std::unordered_map<uint32_t, bool> contact_now_;   // watched body -> on the ground
    std::vector<uint32_t> touched_;   // loose props in contact last frame
    std::unordered_map<uint32_t, float> bump_cd_;   // handle -> seconds until it may be bumped again
    std::unordered_set<uint32_t> led_;
    std::vector<Met> met_;
    std::vector<uint32_t> touched_led_;                  // bump_cd_ and touched_, of those
    std::unordered_map<uint32_t, float> bump_led_;
    float     bump_transfer_ = 1.0f;
    struct Pose { float pos[3], rot[4]; };
    std::unordered_map<uint32_t, Pose> was_;    // every moving body, before the last step
    std::unordered_map<uint32_t, Pose> going_;  // a kinematic body: where it was told to be
    float     between_ = 1.0f;
    SeaParams sea_;
    std::function<float(float, float)> column_height_;
    WaveFn wave_fn_;
    DryFn dry_fn_;
    // What floats (ADR-026 phase 0).
    void float_bodies(float dt);
    void draw_between(uint32_t key, float pos[3], float rot[4]) const;
    void note_water(const WaterEvent& e);
    Buoyancy buoy_;
    std::unordered_map<uint32_t, float> float_density_;     // prop handle -> kg/m^3
    std::unordered_set<uint32_t> thrown_;                   // what add_compound made: the player passes through it
    std::unordered_map<uint32_t, float> ragdoll_density_;   // ragdoll handle -> kg/m^3
    std::unordered_map<uint32_t, float> wet_;               // body key -> the surface over it last step
    std::unordered_map<uint32_t, float> asleep_surf_;       // a sleeping body's water when it slept
    std::vector<WaterEvent> water_events_;
    std::vector<WaterBody>  wet_list_;   // the props and ragdoll parts in the water, last step

    // THE PLAYER IS 1.80 M TALL. Jolt's capsule takes the half height of
    // its CYLINDER, so the body is 2 x (half_height_ + radius_) -- and at
    // 0.80 that was 2.30 m, half a metre taller than the character drawn
    // inside it and half a metre taller than the agent the NAVMESH is
    // built for (nav_tile.h: radius 0.4, height 1.8). Three numbers that
    // describe one person disagreed, and the mesh was promising headroom
    // the body did not have: a doorway two metres under a beam, which is
    // every doorway anyone builds, was simply too low to walk through.
    // 0.55 + 0.35 is the honest 1.80, and the walk camera's pivot at
    // 1.55 m over the feet lands where a head does.
    //
    // AND THEN 1.70 (2026-12-06): a roof's lattice is on its plate's TOP,
    // so the plate's underside at an eave hangs 0.17 m (45 degrees) or
    // 0.13 m (the shallow pitch) below the wall top it rests on, and a
    // doorway under an eave left 1.77 m over a deck against a 1.80 m body
    // and Jolt's 2 cm of padding. 1.70 clears it by 7 cm, the navmesh's
    // agent is 1.70 with it, and the drawn body is scaled to fit.
    float radius_ = 0.35f;
    float half_height_ = 0.50f;
    bool  crouched_ = false;
    bool  held_ = false;
    float held_at_[3] = {0, 0, 0};
};

}  // namespace engine

#endif  // ENGINE_PHYSICS_WORLD_H
