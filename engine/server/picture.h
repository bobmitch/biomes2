// ---------------------------------------------------------------------------
// WHAT IS DRAWN OF WHAT MOVES (docs/adr-036-multiplayer.md phase 3), out of a player's
// own copy of the world (mirror.h): the creatures, the felled wood, what lies and flies
// about. The rest of that copy stands still and is drawn as it is.
//
// EVERY THING IS SHOWN AS IT WAS AT ONE MOMENT, its own a moment ago (places.h): where it
// was then, and what it was then. Told at once that a tree is down, a log in two or a
// meal picked up, this goes on showing what was there until the moment that is drawn has
// come to it, so nothing is missing between the one and the other.
//
// WHAT NOBODY SENDS IS MADE UP HERE, once each and the same way the host's own picture
// has it: that a blow or a swing began, that a creature flinched, the crown coming off a falling
// tree in clumps, a round of firewood fading into the wood it is worth, a pile popping
// up. None of it is ever asked about.
//
// No graphics: a list of bodies and where they are. Whoever has a screen poses them.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_PICTURE_H
#define ENGINE_SERVER_PICTURE_H

#include "engine/server/mirror.h"
#include "engine/trees/felling.h"
#include "engine/trees/tree_field.h"

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <unordered_map>
#include <vector>

namespace engine {
namespace server {

// EVERYBODY ELSE'S BODY, as it is to be drawn: out of a player's copy (Picture), or on the
// host's machine out of what their own machines say (Bodies::drawn) and what it knows of
// those it moves itself. All of one person is of one moment.
struct Person {
    int   id = 0;
    PersonState is;
    float at[3] = {0, 0, 0}, yaw = 0.0f, pitch = 0.0f;
    float speed = 0.0f, vertical = 0.0f;
    bool  grounded = true, swimming = false, crouched = false;
    float stagger = -1.0f;                 // 0..1 through one, under 0 in none
    bool  fore = false;
    Act   act = Act::None;                 // over by itself when its tool's or its load's time is up
    float act_t = 0.0f;
    int   with = -1;
    // Since the last picture:
    bool  began = false;                   // ... that act, if it is one that runs
    bool  staggered = false;
    uint32_t cuts = 0;                     // goes up whenever they were put somewhere with nothing between
    // ON A VESSEL, her id, and where on her and which way from her bow: `at` and `yaw` are
    // the world's once `decks` has been asked, and hers till then.
    uint32_t on = 0;
    float on_at[3] = {0, 0, 0}, on_yaw = 0.0f;
};
class People {
public:
    // One picture: begin, `see` each there is, end. `when`: the moment they are seen at, on
    // whatever clock goes with `at`; dt 0 for one that is the same again.
    void begin();
    void see(int id, const Place& at, double when, bool cut, const PersonState& is, const player::ItemTable& items, float dt);
    void end();
    // WHERE THOSE ON A VESSEL ARE, every time she is drawn somewhere else: after she has been
    // moved, and before they are drawn. `deck` as Bodies has it, with her heading; one she has no
    // place for is not there to be seen. Whoever goes aboard or ashore is where the two ends say, which
    // are not quite one place here: it is made up over a moment (`dt` seconds have passed).
    using Deck = std::function<bool(uint32_t vessel, const float on[3], float world[3], float& yaw)>;
    void decks(const Deck& deck, float dt);
    const std::vector<Person>& all() const { return all_; }
    void clear() { *this = People(); }
private:
    struct Shown {
        float at[3] = {0, 0, 0}, vertical = 0.0f;
        Act act = Act::None;
        double began = -1.0e9;             // when the act last seen began
        bool staggers = false, seen = false;
        uint32_t cuts = 0;
        uint32_t on = 0;                   // `at` is on this one
        // By decks: what they stood on when last drawn, where in the world, and what they are
        // still drawn away from where they are.
        uint32_t stood = 0;
        float world[3] = {0, 0, 0}, off[3] = {0, 0, 0};
        bool placed = false;
        uint32_t placed_cuts = 0;
    };
    std::map<int, Shown> shown_;
    std::map<int, uint32_t> gone_;         // the number the next body of each is to have
    std::vector<Person> all_;
};
// How long an act that runs is seen for, seconds.
float act_length(const player::ItemTable& items, Act a, int with);

class Picture {
public:
    // Both outlive this.
    void init(const Stores& theirs, const Mirror& m) { s_ = theirs; m_ = &m; }
    // A frame, after the mirror's: `t` is the frame's clock, for what shakes by it.
    void update(float dt, float t);
    void clear();

    // THE CREATURES there are to draw, each at its place, and beside each what its body is
    // doing. `cuts` goes up whenever it was put somewhere with nothing between.
    struct Body {
        float speed = 0.0f, vertical = 0.0f;
        bool  grounded = true, swimming = false;
        float stagger = -1.0f;                 // 0..1 through one, under 0 in none
        bool  fore = false;
        bool  blow = false;                    // it is making one,
        float lands = 0.0f;                    // ... which lands in so many seconds, under 0 since it did
        int   at = 0;                          // ... at this player, 0 at none
        // Since the last frame:
        bool  began = false;                   // ... that blow
        bool  staggered = false, flinched = false;
        // ... THAT BLOW HAS LANDED: for whoever it is at to judge, now, by where they are
        // (docs/adr-036 decision 4). It began there, facing that way.
        bool  landed = false;
        float from[3] = {0, 0, 0}, yaw0 = 0.0f;
        uint32_t cuts = 0;
    };
    const std::vector<mobs::Mob>& mobs() const { return mobs_; }
    const std::vector<Body>& bodies() const { return bodies_; }     // in step with mobs()
    const Body* body(uint64_t serial) const;
    const mobs::Sufferings& suffering() const { return suffering_; }

    // THOSE THAT DIED since they were last asked for, as they were drawn last.
    struct Death { mobs::Mob dead; float vel[3] = {0, 0, 0}; };
    const std::vector<Death>& deaths() const { return deaths_; }
    std::vector<Death> take_deaths() { std::vector<Death> d; d.swap(deaths_); return d; }

    // Everybody there is, this machine's own player among them.
    People people;

    // Felled wood: stumps, logs, clumps of crown. `prev_rot` all 0 but -2 for w is one that
    // was put there (Renderer::set_tree_extras).
    const std::vector<TreeGpuInstance>& wood() const { return wood_; }
    // Which log each of those is, 0 for one that is none.
    const std::vector<uint64_t>& wood_keys() const { return wood_keys_; }
    // Where one is that this machine moves (logs.h), whatever is said of it. False: it does not.
    std::function<bool(uint64_t log, float pos[3], float rot[4])> ours;
    // Those of it on their way somewhere: as drawn the last time and this, for whom they
    // may be coming down on (TreeFelling::fall_on).
    const std::vector<TreeFelling::Falling>& falling() const { return falling_; }
    // What lies and flies about.
    // A blow of this machine's own player on a standing tree, which has shaken for it already.
    void struck(uint32_t tree, float t) { mine_[tree] = t; }
    Drops drops;
    // From the middle of a thing that flies point first to its point, by item (drops.h).
    std::function<float(const std::string& item)> reach;

private:
    struct Shown {                             // what was drawn of one, last time
        float at[3] = {0, 0, 0};
        float health = 0.0f;
        double lands_at = -1.0e9;              // the blow last seen begin
        bool  due = false;                     // ... and not yet seen to land
        float from[3] = {0, 0, 0}, yaw0 = 0.0f;
        bool  staggers = false, seen = false;
        uint32_t cuts = 0;
        mobs::Mob mob;
        float vel[3] = {0, 0, 0};
    };
    struct Wood { TreeFelling::LogState s; double at = 0.0; float vel[3] = {0, 0, 0}; float health = 0.0f, hit = -100.0f; bool seen = false, crowned = false; };
    struct Fading { TreeFelling::LogState s; float left = 1.0f; };
    struct Clump { TreeFelling::Clump c; float vel[3] = {0, 0, 0}; float still = 0.0f, age = 0.0f, fade = 1.0f; bool down = false; };
    struct Lying { Drops::Drop d; float pop = 1.0f; double pulled_at = -1.0; bool seen = false; };

    void creatures(float dt);
    void persons(float dt);
    void felled(float dt, float t);
    void lying(float dt);

    Stores s_;
    const Mirror* m_ = nullptr;
    std::vector<mobs::Mob> mobs_;
    std::vector<Body> bodies_;
    mobs::Sufferings suffering_;
    std::vector<Death> deaths_;
    std::unordered_map<uint64_t, Shown> shown_;
    std::unordered_map<uint64_t, Wood> logs_;
    std::vector<Fading> fading_;
    std::unordered_map<uint32_t, float> mine_;
    bool had_all_ = false;                     // the last time
    std::vector<Clump> clumps_;
    std::vector<TreeGpuInstance> wood_;
    std::vector<uint64_t> wood_keys_;
    std::vector<TreeFelling::Falling> falling_;
    std::unordered_map<uint64_t, Lying> lying_;
    std::vector<Lying> going_;                 // left to fade where they lay
};

}  // namespace server
}  // namespace engine

#endif
