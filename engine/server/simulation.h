// ---------------------------------------------------------------------------
// THE SIMULATION (docs/adr-036-multiplayer.md phase 3, step 2): the creatures
// and what they need to live -- zones and spawning, senses and scripts, blows,
// bodies, the navmesh -- everything that falls, rolls or floats: felled
// trees, what lies or flies about, the dead -- and what a hit DOES (hits.cpp):
// health, poise, bleeding and burning, a death and its loot, a wall coming down,
// and the fires that are built. Sixty steps a second. The game and the
// windowless server run this same class; it knows nothing of a window, a camera
// or a renderer, and its library cannot include one.
//
// It is told of the PLAYERS, it does not have them: each one's machine runs
// their body (decision 3) and judges the blows that land on them (decision 4).
// What it cannot answer for itself it asks through the functions below.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_SIMULATION_H
#define ENGINE_SERVER_SIMULATION_H

#include "engine/build/cover.h"
#include "engine/conditions.h"
#include "engine/mobs/combat.h"
#include "engine/mobs/creatures.h"
#include "engine/mobs/locomotion.h"
#include "engine/mobs/minds.h"
#include "engine/nav/nav_world.h"
#include "engine/player/recipes.h"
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
    // `fight` is the blows' part of the step: blows() and step_conditions(), below,
    // and round them whatever the caller has to judge or show.
    void step(const Frame& f, const std::function<void(float dt)>& fight);

    // ... and of what falls, rolls and floats: the bodies, then felling's and the
    // drops' own rules on where that left them. The players' bodies are not in it.
    // `left`: until the frame's moment, this step included (update_bodies).
    // The same on the machine of one who has joined (docs/adr-036 phase 4), where the wood
    // and what lies about are told of: bodies this machine has made for its own eyes.
    void step_own_bodies(float dt, float left = 0.0f);
    void step_bodies(float dt, float left);

    // Seconds stepped so far, the creatures' and the bodies': what moves is where it is
    // as of these, not as of the frame.
    double stepped = 0.0, bodies_stepped = 0.0;

    // Where a creature is to be DRAWN: between its last two steps. Anything that
    // moved it since (a test, a load, a script) is believed instead.
    void drawn(const mobs::Mob& m, float between, float pos[3], float& yaw) const;

    // --- what a hit does (hits.cpp) ---------------------------------------------
    // WHAT IT LOOKS AND SOUNDS LIKE, and what the story makes of it, for whoever
    // has eyes, ears or a story. A server may leave any of them out: nothing here
    // waits for an answer but `body`.
    struct Effects {
        std::function<void(const mobs::Mob&, const mobs::Combat::CreatureBlow&)> bitten;   // by a creature
        std::function<void(const mobs::Mob&)> staggered;
        std::function<void(int player, mobs::Combat::Met)> judged;                // what a blow at somebody at another machine met
        std::function<void(const mobs::Mob&, int condition, int by)> caught;      // it began to bleed or burn
        std::function<void(const mobs::Mob&)> sapped;                             // ... and that took health
        std::function<void(const std::string& name, int by)> succumbed;           // ... or killed it
        std::function<void(const mobs::Mob&, int killer)> dying;   // still to be found; may take it away itself
        // It leaves the world. True if it leaves a BODY here whose bursting is to
        // say when its loot comes out, and where (pay, below).
        std::function<bool(const mobs::Mob&)> body;
        std::function<void(const std::string& item, int count)> nowhere;   // loot with no ground to lie on
        std::function<void(const build::Placed&)> doused;          // rain put this fire out
        std::function<void(int down, bool felled)> pieces_down;    // built things came down: by a tree, or a creature
    } effects;
    // What a creature's blow may meet before anything built (a vessel).
    mobs::Combat::BuildFn vessels;
    // Neither set, nothing bleeds, burns or is refunded. Both outlive this.
    const player::ItemTable*   items = nullptr;
    const player::RecipeTable* recipes = nullptr;

    // A frame of blows: the windups run on, those that come due land. One on a
    // player is `on_player`'s to judge (decision 4), and may be answered with a
    // parry; the rest is done here.
    void blows(float dt, const std::vector<mobs::Combat::Target>& marks, const mobs::Combat::HitFn& on_player);
    void parry(uint32_t id, float poise, float dx, float dz) { parried_.push_back({id, poise, dx, dz}); }
    // WHAT A BLOW AT SOMEBODY ELSEWHERE MET, as their own machine saw it (Target::judges),
    // and if they parried it, how hard on its poise. False: it was not waiting to hear.
    bool judged(uint32_t id, uint64_t serial, int player, mobs::Combat::Met how, float parry, const float feet[3]);
    int creature_blows();                        // on each other: how many landed
    // Both halves, for a caller with nothing of its own to add.
    void fight(float dt, const mobs::Combat::HitFn& on_player);

    // A player's blow on a creature: their machine says who it struck and with
    // what, and what comes of it is worked out here.
    struct Strike {
        uint32_t id = 0;
        int by = 1;                              // player::Player::id
        float damage = 0.0f;                     // to flesh, before how well it suits
        DamageMix types;
        float builds[kConditions] = {0, 0};
        float poise = 0.0f, sneak_mult = 1.0f;
        float point[3] = {0, 0, 0}, dir[3] = {0, 0, 0}, from[3] = {0, 0, 0};
    };
    struct Struck {
        bool landed = false, npc = false, sneak = false, died = false;
        float through = 1.0f;
    };
    // `landed`: told once it has, before anything that might take it away.
    Struck strike(const Strike& s, const std::function<void(const mobs::Mob&, float through)>& landed = nullptr);
    // What share of any harm a creature standing there takes, by how many players are near
    // (CreatureTable::tougher): 1 for one or none.
    float softness(const float at[3]) const;
    // Its poise: true if this one broke it.
    bool wear(mobs::Mob& m, float poise, float dx, float dz);

    // BLEEDING AND BURNING (conditions.h), on creatures. A PLAYER'S are not here:
    // what a blow builds on them goes by the armour, guard and dodge their own
    // machine judged it with, and what stops it by how they move, so they are
    // theirs, like their health.
    using Afflicted = mobs::Suffering;
    mobs::Sufferings afflicted;                            // by creature
    // `k` times what a blow `builds`; `by` a player, 0 nobody.
    void afflict(const mobs::Mob& m, const float builds[kConditions], float k, int by);
    void step_conditions(float dt);
    bool in_fire(const float feet[3]) const;               // as of the last step_conditions
    float rain_on(const float feet[3], float h) const;     // on a body so tall: how hard, 0 with anything over it

    // A DEATH, whoever brought it (0 for no player). THE LOOT IS OWED FROM THAT
    // MOMENT, by this: rolled from the creature, thrown at once where nothing
    // holds a body for it, and otherwise when that body bursts (`pay`), which is a
    // picture and each machine's own. One that never says is not waited for past
    // kBodyWaits, and a save waits for none.
    bool die(uint32_t id, int killer);
    void leave(uint32_t id);                     // ... without the story hearing
    void pay(uint64_t serial, const float* at);  // Mob::serial; null: where it stood
    // WHEN IT BURSTS IS TOLD to whoever else has a body of it lying (server/feed.h),
    // before it does: the loot is one, and comes out of every body at one time. A body
    // here says it, as it begins to swell. With none here and somebody elsewhere to see
    // it (`watched`), it is kBurstAfter from the death.
    bool watched = false;
    void bursts(uint64_t serial, float in_s);
    struct Bursting { uint64_t serial = 0; double at = 0.0; };    // on bodies_stepped's clock
    std::vector<Bursting> take_bursting() { std::vector<Bursting> b; b.swap(bursting_); return b; }
    void pay_all();
    bool owes(uint64_t serial) const;
    std::vector<std::pair<size_t, int> > roll_loot(const mobs::Mob& m, uint64_t* h_out = nullptr) const;
    int throw_loot(const mobs::Mob& m, const float* from = nullptr);

    // WHAT IS BUILT. A blow on a piece, whoever's: true if it came DOWN, what was
    // cooking on it and all it cost then lying where it stood.
    bool take_blow(uint32_t piece, float damage);
    void spill(uint32_t piece);                  // what a spit has on it, to the ground
    int recipe_of(int type) const;               // the recipe that builds it, -1 none
    // What comes back of a recipe's cost item. A fire's fuel is the exception to
    // "in full": what is still unburnt (`fuel_left`, -1 for no fire).
    int returned(const player::RecipeDef& r, size_t c, float fuel_left) const;
    float fuel_left(uint32_t piece) const;
    // Fires: burning down and cooking by the world's clock, and rain on those with
    // no cover, `dt` of play.
    void step_fires(float dt);
    const build::Cover& cover_of(const build::Placed& q);

    // This session's, for the reports.
    struct Tally {
        uint32_t killed = 0;
        uint64_t by_conditions = 0, by_creatures = 0, staggers = 0, sneaks = 0, loot = 0;
        uint64_t met[int(mobs::Combat::Met::kCount)] = {0, 0, 0, 0}, unanswered = 0;   // blows at players
    } tally;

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
    struct Parry { uint32_t id; float poise, dx, dz; };
    struct Owed { mobs::Mob dead; float t, waits; };
    bool built() const { return builds_ && builds_->table(); }
    void refund(int type, const float where[3], float fuel_left);
    void tell_settled();                         // its script, how its blow went
    void trees_on_builds();                      // what felling may land on, and
    void spend_build_hits();                     // ... what it did
    void rain_on_fires(float dt);

    std::vector<Parry> parried_;
    std::vector<Owed> owed_;
    std::vector<Bursting> bursting_;
    std::vector<std::array<float, 3> > hearths_;
    build::CoverCheck cover_;
    double cooked_to_ = -1.0;                    // the clock, as of the last step_fires
    std::unordered_map<uint64_t, Pose> poses_;   // by Mob::serial
    GameWorld* world_ = nullptr;
    PhysicsWorld* physics_ = nullptr;
    build::Structures* builds_ = nullptr;
    std::unordered_map<uint64_t, bool> logs_;    // felled piece -> at rest, as last seen
    std::vector<std::array<float, 3> > camp_;
    uint64_t camp_gen_ = ~0ull;
};

// Less than this is no rain at all.
const float kRainMin = 0.02f;
// Not noticing somebody this long is being open to a sneak attack from them, s.
const double kSneakUnawareS = 3.0;
// A body has this long to burst before its loot comes out without it, s. The
// slowest there is lies down, swells and bursts in under 13.
const float kBodyWaits = 30.0f;
// From a death to its loot where only others see the body: to fall, lie a moment and swell.
const float kBurstAfter = 3.6f;

// Past this nobody makes out a creature appearing.
const float kMakeOut = 250.0f;

}  // namespace server
}  // namespace engine

#endif
