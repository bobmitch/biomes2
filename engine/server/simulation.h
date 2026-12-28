// ---------------------------------------------------------------------------
// THE SIMULATION (docs/adr-036-multiplayer.md phase 3, step 2): the creatures
// and what they need to live -- zones and spawning, senses and scripts, blows,
// bodies, the navmesh -- and everything that falls, rolls or floats: felled
// trees, what lies or flies about, the dead. Sixty steps a second. The game and the
// windowless server run this same class; it knows nothing of a window, a camera
// or a renderer, and its library cannot include one.
//
// It is told of the PLAYERS, it does not have them: each one's machine runs
// their body (decision 3) and judges the blows that land on them (decision 4).
// What it cannot answer for itself it asks through the functions below.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_SIMULATION_H
#define ENGINE_SERVER_SIMULATION_H

#include "engine/mobs/combat.h"
#include "engine/mobs/creatures.h"
#include "engine/mobs/locomotion.h"
#include "engine/mobs/minds.h"
#include "engine/nav/nav_world.h"
#include "engine/server/fixed_step.h"
#include "engine/trees/felling.h"
#include "engine/world/prop_shapes.h"

#include <array>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine {
class GameWorld;
class PhysicsWorld;
namespace build { class Structures; }
namespace server {

const float kNavRadius = 192.0f;   // the active zones' 128 m and room for a path out of them

class Simulation {
public:
    using Points = mobs::Creatures::Points;

    mobs::CreatureTable table;
    mobs::Creatures     creatures;
    mobs::Combat        combat;
    mobs::Locomotion    loco;
    mobs::Minds         minds;
    nav::NavWorld       nav;
    PropShapes          props;                    // trunks and rocks: the navmesh's, felling's
    TreeFelling         felling;                  // trunks to walk into, and trees that have come down
    bool creatures_ok = false, minds_ok = false, nav_ok = false;
    bool wander = true;                           // the stand-in behaviour for kinds with no script

    // Everyone a blow may be meant for, as they stand now.
    std::function<std::vector<mobs::Combat::Target>()> targets;
    // Whether the trees are there to be walked round (the game can hide them).
    std::function<bool()> trees_on;
    // More for the navmesh to go round: a test's obstacles.
    std::function<void(nav::TileInput&)> more_obstacles;

    // `world`, `physics` and `builds` outlive this. The creatures' table is read
    // here; false, with why, if it will not load (the world then has none).
    bool load_table(GameWorld& world, const char* path, std::string& error);
    bool init_nav(GameWorld& world, build::Structures& builds, int threads, std::string& error);
    bool init_minds(PhysicsWorld& physics, std::string& error);
    void init_bodies(GameWorld& world, PhysicsWorld& physics);

    // --- a step ---------------------------------------------------------------
    struct Frame {
        double now = 0.0;                         // the world's clock, game seconds
        Points round;                             // zones wake round these
        Points bodies;                            // creatures near these get a physics body
        std::vector<mobs::Minds::Player> players; // as creatures perceive them
        mobs::SpawnEnv env;
    };
    // `fight` is the blows' part of the step, whose rules for what a blow does
    // to a player are not here (fight_plain, below, only reports them).
    void step(const Frame& f, const std::function<void(float dt)>& fight);

    // ... and of what falls, rolls and floats: the bodies, then felling's and the
    // drops' own rules on where that left them. The players' bodies are not in it.
    // `left`: until the frame's moment, this step included (update_bodies).
    void step_bodies(float dt, float left);

    // Where a creature is to be DRAWN: between its last two steps. Anything that
    // moved it since (a test, a load, a script) is believed instead.
    void drawn(const mobs::Mob& m, float between, float pos[3], float& yaw) const;

    // Blows creatures landed on each other: the damage by type, who hears of it
    // and who dies. What it looks like, wears down or leaves behind is the
    // caller's. Returns how many landed.
    struct Struck {
        std::function<void(mobs::Mob&, const mobs::Combat::CreatureBlow&, float through)> hit;  // health already taken
        std::function<void(mobs::Mob&, const mobs::Combat::CreatureBlow&)> wear;                 // it lived
        std::function<void(uint32_t id)> died;
    };
    int creature_blows(const Struck& s);
    // The blows with nobody to judge them: reported to `on_player`, and between
    // creatures applied, a dead one simply gone.
    void fight_plain(float dt, const mobs::Combat::HitFn& on_player);

    // --- the world, as a creature finds it ------------------------------------
    // The navmesh round these, made again where a felled log has come to rest or
    // begun to roll.
    void stream_nav(const std::vector<std::array<float, 2> >& at);
    void gather(nav::TileInput& in) const;
    bool ground(float x, float z, float& y) const;            // somewhere to spawn
    float slope(float x, float z) const;
    float biome_weight(float x, float z, int b) const;
    bool trees_within(float x, float z, float r) const;
    bool build_within(float x, float z, float r);
    const std::vector<std::array<float, 3> >& camp_points();  // the pieces a camp is made of
    bool clear(const float a[3], const float b[3]) const;     // a line of sight, against physics
    // Whether somebody standing there and facing that way could make out a head
    // over there: for one whose camera is not here to ask.
    bool could_see(const float feet[3], float yaw, const float head[3]) const;

private:
    struct Pose { float before[3], after[3], yaw0 = 0.0f, yaw1 = 0.0f; };
    std::unordered_map<uint64_t, Pose> poses_;   // by Mob::serial
    GameWorld* world_ = nullptr;
    PhysicsWorld* physics_ = nullptr;
    build::Structures* builds_ = nullptr;
    std::unordered_map<uint64_t, bool> logs_;    // felled piece -> at rest, as last seen
    std::vector<std::array<float, 3> > camp_;
    uint64_t camp_gen_ = ~0ull;
};

// Past this nobody makes out a creature appearing.
const float kMakeOut = 250.0f;

}  // namespace server
}  // namespace engine

#endif
