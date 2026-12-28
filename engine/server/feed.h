// ---------------------------------------------------------------------------
// WHAT A WORLD'S CHANGES ARE TOLD TO ITS PLAYERS BY (docs/adr-036-multiplayer.md
// decisions 5 and 7; phase 3): the host's end. The other is mirror.h.
//
// EACH PLAYER IS OWED THINGS. A thing that changes is owed to everybody who is told
// of its kind of place; one that is owed is sent as it is when its turn comes, whole,
// and is owed no longer. So a wall struck ten times while the line was busy goes
// once, and JOINING IS BEING OWED EVERYTHING: what changes before its turn is sent
// as it has become, what changes after is owed again, and nothing has to be put in
// order against anything, because all of it goes down one line in the order it was
// sent.
//
// A DIG IS THE EXCEPTION, being an act and not a state: a sphere of thirty bytes for
// some hundreds of voxels, done by everybody in the host's order. It is only good on
// ground that is the same to start with, so a player still owed any brick it reaches
// is owed the bricks it wrote instead.
//
// WHERE A CHANGE IS NOTICED is one place a store, never here and never at a call:
//   digs     GameWorld::dig_done, which every write of the ground ends in
//   pieces   Structures::write, insert and remove: there is no other way to one
//   trees    TreeFelling::hurt_tree and fell; ore Mining::strike; plants Forage::pick and
//            strike (touched.h in each)
//   logs and drops are moved by physics and by dozens of rules, so they are looked
//            at instead: every one, each time, against the mark of it as last told
// What somebody forgets all the same is found by the MARKS: a round of every thing a
// player has been told of, over and over, a few at a time (things.h). Theirs differs:
// they say so, and are owed it.
//
// HOW MUCH BY DISTANCE. What is within kNear goes at once, nearest first. Further off
// it waits kFarWait, to be sent once for however often it changes, and goes after
// what is near. What lies about is told of only within kSight. All that is permanent
// is told of wherever it is: it is what the place looks like from the next hill, and
// most of it is a few bytes.
//
// With nobody joined it does nothing.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_FEED_H
#define ENGINE_SERVER_FEED_H

#include "engine/server/things.h"
#include "engine/world/game_world.h"

#include <array>
#include <functional>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace engine {
namespace server {
class Link;

const float kNear = 192.0f;              // metres, flat: as far as anything there can be touched
const float kFarWait = 1.0f;             // seconds
const float kSight = 192.0f;             // drops are told of from here,
const float kOutOfSight = 224.0f;        // ... and forgotten past here
const float kRound = 96.0f;              // told of all within this, they can begin to play

class Feed {
public:
    // All of them outlive this.
    void init(const Stores& s, Link& link) { s_ = s; link_ = &link; }

    // Somebody has come, with the seed and nothing else, and somebody has gone.
    void join(int player);
    void leave(int player) { seats_.erase(player); }
    bool joined(int player) const { return seats_.count(player) != 0; }
    size_t joined() const { return seats_.size(); }
    // Where they are, x and z: false for nobody by that number.
    std::function<bool(int player, float at[2])> where;
    // The host's world has been replaced under them, or what was on its way to them
    // was lost: they are told of everything again.
    void restart();

    // Seconds of play pass, `rate` game seconds in each (0 paused). It sends
    // kEvery apart; `now`: what there is to send goes at once.
    void update(float dt, float rate, bool now = false);
    static constexpr float kEvery = 0.05f;

    // A player says one of these is not as the marks have it.
    void amiss(int player, What w, uint64_t key);

    // Bytes a second a player is sent at most, and how many may be on their way
    // unacknowledged. The line's own business once it can measure itself.
    float rate = 128.0f * 1024.0f;
    size_t window = 64 * 1024;
    float marks_every = 1.0f;            // seconds between one stretch of marks and the next, a player

    size_t owed(int player) const;
    struct Tally {
        uint64_t digs = 0, dig_as_bricks = 0, bricks = 0, things = 0, gone = 0, marks = 0, amiss = 0, clocks = 0;
    } tally;

private:
    static const int kKinds = int(What::kCount);
    struct Owe { double due = 0.0; float at[2] = {0, 0}; bool placed = false, force = false; };
    using Turn = std::pair<float, std::pair<int, uint64_t> >;   // how far off, and which
    struct Seat {
        std::set<uint64_t> known[kKinds];                    // told of, and not that it has gone
        std::unordered_map<uint64_t, Owe> owed[kKinds];
        // The owed by distance, the nearest last, as they lay when it was sorted, and
        // those owed since then.
        std::vector<Turn> order, fresh;
        float sorted_at[2] = {0, 0};                         // where the player was
        double now = 0.0;                                    // seconds since they came
        float at[2] = {0, 0};
        float purse = 0.0f;                                  // bytes they may be sent now
        float marked = 0.0f;                                 // since the last stretch of marks
        int   mark_kind = 0;
        uint64_t mark_from = 0;
        bool  ready = false, whole = false;                  // told so
        bool  clocked = false;
        float since_clock = 0.0f;
        ClockState clock;                                    // as they were last told
    };
    void owe(Seat& t, What w, uint64_t key, bool force = false);
    void owe_all(Seat& t, What w);
    void notice(std::vector<std::pair<What, uint64_t> >& changed, bool all[kKinds]);
    void digs(int player, Seat& t);
    void sight(Seat& t);
    void clock(int player, Seat& t, float dt, float rate);
    void send(int player, Seat& t);
    bool send_one(int player, Seat& t, What w, uint64_t key);
    void marks(int player, Seat& t, float dt);
    ClockState now(float rate) const;

    Stores s_;
    Link* link_ = nullptr;
    std::map<int, Seat> seats_;
    std::vector<GameWorld::DigOp> digs_;                     // since last time
    std::unordered_map<uint64_t, uint32_t> seen_[2];         // logs and drops, as last looked at
    float since_ = 0.0f;
};

}  // namespace server
}  // namespace engine

#endif
