// ---------------------------------------------------------------------------
// KEEPING A WORLD (docs/adr-036-multiplayer.md phase 6): what there is to be done for one
// whoever keeps it, the game of somebody who plays or hosts in it or the server with nobody
// at it. Its files, read and written; the sea and the wind its vessels are stepped by and
// their hulls to walk into; what things from a hand weigh, and what becomes of one that has
// been thrown.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_KEEP_H
#define ENGINE_SERVER_KEEP_H

#include "engine/player/items.h"
#include "engine/props/drops.h"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine {
class GameWorld;
class Mining;
class PhysicsWorld;
class QuadAnimator;
struct CharacterModel;
namespace build { class PieceTable; class Rafts; class Structures; }
namespace mobs { class CreatureTable; struct Mob; }
namespace progress { class WorldClock; class WorldState; }
namespace server {
class Simulation;
class Story;

// --- a world's files ---------------------------------------------------------------------------
// Any may be null: there is none of that in it, and its file is neither read nor written.
struct Files {
    GameWorld* world = nullptr;
    Simulation* sim = nullptr;
    build::Structures* builds = nullptr;
    build::Rafts* vessels = nullptr;
    Mining* mining = nullptr;
    Story* story = nullptr;
    progress::WorldState* state = nullptr;
    progress::WorldClock* clock = nullptr;
    // What only its keeper has (the bushes, which are drawn): done with the rest.
    std::function<bool(const std::string& dir, std::string& err)> save_more, load_more;
};
bool save_files(const Files& f, const std::string& dir, const std::string& name, std::string& err);
// ... beside the last save, and in its place once it is whole.
bool save_files_whole(const Files& f, const std::string& dir, const std::string& name, std::string& err);

struct Loaded {
    bool any = false;          // something was read
    bool mismatch = false;     // a file (or world.txt) belongs to another world
    bool meta = false;         // world.txt was there
    std::string broken;        // a file that is there and could not be read, and why
    std::string err;
};
// A file that is not there is left alone (an older snapshot holds three of them). A world.txt
// that names ANOTHER world refuses the whole folder: each would refuse itself, and that is
// the one honest thing to say.
Loaded load_files(const Files& f, const std::string& dir);

// What the tables of data name in each other, found missing: empty, or what is wrong.
std::string drops_unknown(const mobs::CreatureTable& t, const player::ItemTable& items);
std::string foods_unknown(const build::PieceTable& t, const player::ItemTable& items);

// --- vessels -------------------------------------------------------------------------------------
float sea_under(const GameWorld& w, const PhysicsWorld& p, float x, float z);       // waves, no wakes
void  vessel_world(build::Rafts& R, const GameWorld& w, const PhysicsWorld& p, const std::function<float(float, float)>& water);

// Every vessel's hull, for others to walk into and stand on.
class Hulls {
public:
    void follow(const build::Rafts& R, PhysicsWorld& p, float dt);
    uint32_t vessel_of(uint32_t body) const;         // 0 none of theirs
    std::unordered_map<uint32_t, std::vector<uint32_t> > bodies;
};

// --- things from a hand ---------------------------------------------------------------------------
// WHAT EACH ITEM IS ON THE GROUND (items.json `drop_shape`), and whether it stays there.
void drop_kinds(const player::ItemTable& items, Drops& drops);
// THE BODY OF ONE THROWN OR DROPPED is the thing's own shape: the haft, a six-sided stick (a
// round one never stops rolling: felling.h's logs), and the head, the hull of what stands out
// of it, each as heavy as what it is made of. So it lands on its head or its butt, turns about
// where its weight is, and lies as it would. `made`: its mesh, moved to that middle.
void held_bodies(const player::ItemTable& items, Drops& drops,
                 const std::function<void(int item, CharacterModel&, const float mid[3])>& made = nullptr);

// WHAT IS THROWN, after the drops' own step: what it hits, the knock of it landing, the water
// putting a torch out; and what it stuck in or lay on being gone.
class Thrown {
public:
    const player::ItemTable* items = nullptr;
    GameWorld* world = nullptr;
    PhysicsWorld* physics = nullptr;
    Simulation* sim = nullptr;

    // For whoever has eyes, ears or a skill. Any may be left out.
    std::function<const QuadAnimator*(uint32_t creature)> pose;                   // how a creature is seen to stand
    std::function<float(const Drops::Drop&, int item)> skill;                     // times its damage
    std::function<void(const Drops::Drop&, const float at[3])> met;               // it has met somebody, there
    std::function<bool(uint32_t creature, int item, const Drops::Drop&)> stays;   // it is left standing in them
    std::function<bool(const Drops::Drop&, int item, uint32_t creature, const float at[3], const float dir[3], const player::ToolStats&)> strikes;
    std::function<void(const Drops::Drop&, int item, float cost)> wore;
    std::function<void(const Drops::Drop&, int item)> broke, doused;
    std::function<void(const Drops::Drop&, const float at[3], const float from[3], float speed, bool stuck)> landed;

    // `near`: whoever is on foot with ground to stand on. Physics has none elsewhere for a
    // thing to be found lying on.
    void step(float dt, const std::vector<std::array<float, 3> >& near);

    static constexpr float kWide = 0.18f;    // half a metre of torch, turning end over end
    static constexpr float kPoint = 0.1f;    // a spear's point

    // The blow itself, as its thrower's: what `strikes` does if it is not set.
    bool strike(const Drops::Drop& d, uint32_t creature, const float at[3], const float dir[3], const player::ToolStats& t);
    // What it stuck in: ground asked for already.
    player::Contact solid_at(const float p[3]) const;

    // The nearest creature whose body the way from a to b passes within `pad` of.
    bool meet(const float a[3], const float b[3], float pad, uint32_t& id, float at[3]) const;

private:
    void wear(const Drops::Drop& d, int item, player::Contact what, float times);
    float look_ = 0.0f;
    std::vector<Drops::Drop> held_;
};

}  // namespace server
}  // namespace engine

#endif
