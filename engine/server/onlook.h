// ---------------------------------------------------------------------------
// WHAT OTHERS DO, SEEN AND HEARD (docs/adr-036-multiplayer.md, "Seen and heard of others").
//
// `Shows` is what one act throws up and sounds like: the chips, sparks, blood and leaves,
// and the knock. Whoever does a thing calls it, and so does everybody who sees it done, so
// there is one place that says what a blow looks like.
//
// `Onlook` is the onlooker. NOTHING IS SENT FOR IT: another person's body is told of with
// what it is at and since when (Act), so the moment their axe lands is known here, and where
// they stood and looked. What it lands on is worked out by the same wedge the one who swung
// it had (player/swing_volume.h), through the world as it is here. What the world is then told
// to have become of it says the rest: that the tree goes, that ore broke off, and that a
// blow landed which from here seemed to miss.
//
//   in a COPY of the world (a guest, wherever the host is) all of that is so;
//   on a HOST's own machine a guest's request says exactly what was struck and where, and
//   waits here until the body that struck it is seen to (`knows`).
//
// Nothing of it is ever asked about, and all of it may be wrong by a hair. Nothing is
// raised for what was over before somebody was in sight, nor for this machine's own player.
//
// No graphics: whoever has eyes and ears says what a burst and a sound are.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_ONLOOK_H
#define ENGINE_SERVER_ONLOOK_H

#include "engine/mobs/creatures.h"
#include "engine/player/items.h"
#include "engine/props/drops.h"
#include "engine/props/forage.h"
#include "engine/server/messages.h"
#include "engine/server/things.h"
#include "engine/trees/felling.h"

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace engine {
struct PropShapes;
namespace server {
struct Person;
class Picture;

class Shows {
public:
    // A burst of a row of particles.json, as Renderer::emit_particles has it, and a sound of audio.json.
    std::function<int(const char* row, const float pos[3], const float dir[3], float radius, float size, int count)> burst;
    std::function<void(const char* id, const float pos[3], float gain)> sound;
    // What a pick knocks out of the ground besides: a puff, and pebbles.
    std::function<void(const float hit[3], const float fwd[3], bool refused)> debris;
    std::map<std::string, int> tally;            // of each, how many times

    void swung(const float eye[3], const float fwd[3], bool fist);
    // Wood: one knock a swing, and chips at every bite, with leaves out of a standing crown.
    void knock(const float at[3], bool hard, float gain = 1.0f);
    void bite(const float at[3], const float fwd[3], const float up[3], bool standing, int times = 1);
    void tree_falls(const float at[3]);
    void ore_hit(const float at[3], const float fwd[3], bool pick);         // and any rock
    void ore_breaks(const float at[3], const float fwd[3], int chunks);
    void piece_hit(const float at[3], const float fwd[3]);
    int  sapling(const float crown[3]);
    void blood(const float at[3], const float dir[3]);
    void flesh(const float at[3], float gain = 1.0f);                       // the sound of it
    void crit(const float at[3], const float dir[3]);
    void dug(const float hit[3], const float fwd[3]);
    void dig_refused(const float hit[3], const float fwd[3]);
    void placed(const float at[3]);
    void taken_down(const float at[3]);
    void splinters(const float at[3]);                                      // a vessel's
    void guarded(const float feet[3], float yaw, bool parry);
    void bitten(const float at[3]);                                         // a creature by another
    void creature_staggers(const float feet[3]);
    void threw(const float from[3]);
    void drew(const float feet[3]);
    void loosed(const float from[3]);
    void lands(const float at[3], const float back[3], float speed, bool stuck);   // what was thrown
    void hurt(const float feet[3]);
    void staggered(const float feet[3]);
    void leapt(const float feet[3]);                                        // a jump, a dodge
    void landed(const float feet[3], float fell);
    void step(const float feet[3], const float back[3], float gait_db, bool wood);
    void stroke(const float at[3], float hard);                             // a swimmer's

private:
    int  throws(const char* row, const float pos[3], const float dir[3], float radius = -1.0f, float size = 1.0f, int count = 0);
    void says(const char* id, const float pos[3], float gain = 1.0f);
};

class Onlook {
public:
    // Both outlive this. `knows`: this is the host's own world, and `did` is told.
    void init(const Stores& s, const PropShapes& shapes, bool knows);
    void clear();
    Shows shows;
    int   me = 0;                                // this machine's own player

    // For whoever has them. How far a body is through its stride, 0..1 with a foot down at each
    // half, under 0 if nobody knows; how loud a pace is, dB; a swing through the bushes, which
    // are each picture's own; an arrow somebody has let go, which nobody is told of; and which
    // way the blow went that a creature has just taken.
    std::function<float(int person)> phase;
    std::function<float(float speed)> gait;
    std::function<void(const float eye[3], const float fwd[3], const player::ToolStats& tool)> bushes;
    std::function<void(const Person& p, int bow, float drawn)> arrow;
    std::function<void(uint32_t creature, const float at[3], const float dir[3])> struck;

    // IN A COPY: a word of the world's, BEFORE it is done; and what this machine's own
    // player asks for, and gets.
    void told(const Event& e);
    void mine(const Request& q);
    void mine(const Request& q, const Answer& a);
    // ON A HOST: what somebody asks for, before and after it is done.
    void asked(const Request& q);
    void did(const Request& q, const Answer& a);

    // A picture: everybody as they are drawn in it, and in a copy the rest of it.
    void update(float dt, const float ear[3], const std::vector<Person>& people, const Picture* pic);

    static constexpr float kNear = 90.0f;        // metres: nothing further carries

private:
    enum class Of : uint8_t { Wood, Log, Ore, Sapling, Piece, Creature, Ground };
    using Key = std::pair<int, uint64_t>;
    // Something a blow may land on.
    struct Target {
        Of    of = Of::Wood;
        uint64_t key = 0;
        TreeFelling::WoodShape wood;
        uint32_t tree = 0;                       // a log's
        Forage::StrikeShape plant;
        mobs::Mob mob;
        int   rock = -1;                         // its kind
        float box[2][3] = {{0, 0, 0}, {0, 0, 0}};
        std::vector<float> tris;
        float at[3] = {0, 0, 0}, r = 0.0f;       // a rock's, about
        float point[3] = {0, 0, 0};              // where it was met
        bool  first = false;                     // ... by the crosshair, before anything else
    };
    // A swing that has landed.
    struct Blow {
        int    who = 0, item = -1;
        double at = 0.0;
        float  eye[3], fwd[3], up[3];
        std::set<Key> hits;
        bool   knocked = false, dug = false;
    };
    // Something that has changed, and has yet to be put down to anybody. On a host by whom is known.
    struct Change {
        Target what;
        double born = 0.0;
        int    by = 0;
        bool   gone = false, felled = false, hard = false, afflicted = false;
        int    broke = 0;
        float  lost = 0.0f, dir[3] = {0, 0, 1};
    };
    struct Seen {                                // of a person
        bool   here = false, landed = true, staggers = false, grounded = true, met = false;
        Act    act = Act::None;
        double began = -1.0e9, guard_up = -1.0e9, guard_met = -1.0e9;
        int    with = -1, half = -1, hand = -1;
        float  drawn = 0.0f, walked = 0.0f, peak = 0.0f, stroke = 0.0f;
        float  swung = 0.0f;                     // how far through the swing last seen
        float  aloft = 1.0f;                     // seconds since they left the ground, if that may yet be a jump
        float  at[3] = {0, 0, 0}, yaw = 0.0f, pitch = 0.0f;
        uint32_t cuts = 0;
    };
    struct Beast { mobs::Mob mob; bool here = false; double gone = -1.0; };
    struct Flight { float at[3] = {0, 0, 0}, v[3] = {0, 0, 0}; bool stuck = false, moved = false, here = false; double seen = 0.0, knocked = -1.0; };
    struct Own { int open = 0; double when = -1.0e9, took = -1.0e9; };

    const player::ToolStats& tool_of(int item) const;
    player::ToolUse use_of(int item) const;
    Blow blow_of(const Person& p) const;
    void person(const Person& p, float dt);
    void feet(const Person& p, Seen& s, float dt);
    void lands(Blow& b);
    void reach(const Blow& b, std::vector<Target>& out) const;
    void raise(Blow* b, const Change& c, const float at[3], const float fwd[3], const float up[3]);
    void result(const Change& c, const float at[3], const float fwd[3]);
    bool about(const Blow& b, const Change& c, float at[3]) const;
    bool swinging(int who, const float near_to[3]) const;
    void changes();
    void creatures(const Picture& pic);
    void flights(const Picture& pic, float dt);
    bool capture(Of of, uint64_t key, Target& t) const;
    void ground_hit(Blow& b);
    static Key key(const Target& t) { return Key(int(t.of), t.key); }

    Stores s_;
    const PropShapes* shapes_ = nullptr;
    bool   knows_ = false;
    double now_ = 0.0;
    float  ear_[3] = {0, 0, 0};
    std::map<int, Seen> seen_;
    std::vector<Blow>   blows_;
    std::vector<Change> changes_;
    std::map<uint64_t, Beast>  beasts_;
    std::map<uint32_t, Flight> flights_;
    std::map<Key, Own> mine_;
    std::vector<std::pair<double, Request> > placing_;      // by this player, not to be heard twice
    float going_[3] = {0, 0, 0};                 // where what is asked to be taken away stood
    bool  has_going_ = false;
};

}  // namespace server
}  // namespace engine

#endif
