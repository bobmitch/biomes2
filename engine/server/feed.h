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
//   logs, drops, creatures and vessels are moved by physics and by dozens of rules, and how a person
//            looks by a dozen more, so they are looked at instead: every one, each time,
//            against the mark of it as last told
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
// WHAT IS ON THE MOVE is besides sent as places (places.h), each kPace by how far off
// it is: all of it twenty times a second within kClose, half as often to twice that,
// five times a second to the end of sight, and a creature whose blow is meant for them
// always as if it were beside them. People go further (kSeen), and past that once a
// second, for the map. Nothing for what is still. There are only so many bytes for it
// (`places_rate`), and where they do not go round, whoever has waited longest for their
// own pace goes first, a blow and a person before the rest, the nearest of any that
// have waited alike.
//
// With nobody joined it does nothing.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_FEED_H
#define ENGINE_SERVER_FEED_H

#include "engine/server/places.h"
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
const float kSight = 192.0f;             // drops and creatures are told of from here,
const float kOutOfSight = 224.0f;        // ... and forgotten past here
const float kClose = 48.0f;              // places every kPace[0] within this, [1] to twice it, then [2]
const float kSeen = 96.0f;               // people, and vessels, for whoever may be on them: [0], [1] to twice it, then [3]
const float kHurtEvery = 0.2f;           // seconds between one word of a creature and the next: it may be burning
const float kRound = 96.0f;              // told of all within this, they can begin to play

// What a player says he has wrong is looked into this many times at once, and a quarter as many each second
// after: each is a thing sent again, and he may have made it up.
const float kComplaints = 4000.0f;

class Feed {
public:
    // All of them outlive this.
    void init(const Stores& s, Link& link) { s_ = s; link_ = &link; }

    // Somebody has come, with the seed and nothing else, and somebody has gone.
    void join(int player);
    void leave(int player) { seats_.erase(player); bodies.forget(player); if (s_.looks) s_.looks->all.erase(player); }
    // THE HOST HAS MOVED SOMEBODY: they woke in their bed, or came into the world. They
    // are drawn there with nothing between, and the place they next give is believed.
    // Whoever moves a player has to say so (a short way is not seen to be a jump).
    void let_jump(int player) { jumped_.insert(player); bodies.let_jump(player); ++tally.jumps; }
    // Somebody ELSEWHERE has been put there by their own machine, which said so.
    void let_jump(int player, const float at[3]) { bodies.let_jump(player, at); ++tally.jumps; }
    bool joined(int player) const { return seats_.count(player) != 0; }
    size_t joined() const { return seats_.size(); }
    // Where they are, x and z: false for nobody by that number.
    std::function<bool(int player, float at[2])> where;
    // The people whose bodies are this machine's own to move, as they stand (`ago` back).
    // Asked just before what has changed is looked for: how they look belongs to that moment.
    std::function<void(std::vector<Place>&)> people;
    // ... and everybody else, as they say. What they say goes to its `take`, at time().
    Bodies bodies;
    // The clock everything told is stamped with: seconds of play since this began.
    double time() const { return time_; }
    // The moment on it that one of these is where it is as of: they go by steps, not
    // by whatever time the last frame was at.
    double stamp(What w) const;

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
    float places_rate = 24.0f * 1024.0f; // of `rate`, for places: they never wait for the rest
    float marks_every = 1.0f;            // seconds between one stretch of marks and the next, a player

    size_t owed(int player) const;
    struct Tally {
        uint64_t digs = 0, dig_as_bricks = 0, bricks = 0, things = 0, gone = 0, marks = 0, amiss = 0, clocks = 0, places = 0, held_back = 0, jumps = 0;
    } tally;

private:
    static const int kKinds = int(What::kCount);
    struct Owe { double due = 0.0; float at[2] = {0, 0}; bool placed = false, force = false; };
    using Turn = std::pair<float, std::pair<int, uint64_t> >;   // how far off, and which
    using Which = std::pair<int, uint64_t>;                     // Place::Of, and its number
    struct Said { double of = -1.0, at = -1.0e9; };             // the moment last sent, and when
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
        std::map<Which, Said> said;                          // places
        std::unordered_map<uint64_t, double> hurt;           // creatures: when last told of
        float breath = 0.0f;                                 // bytes of places they may be sent now
        float complaints = kComplaints;                      // of things they have wrong that are still listened to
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
    void beat();
    void walk(float dt);
    void places(int player, Seat& t, float dt);
    ClockState now(float rate) const;
    void mover(const Place& p, double t);
    // A vessel somebody at another machine steers: where that machine last had her, and when.
    bool steered(uint64_t key, Place& p, double& t) const;

    Stores s_;
    Link* link_ = nullptr;
    std::map<int, Seat> seats_;
    std::vector<GameWorld::DigOp> digs_;                     // since last time
    std::unordered_map<uint64_t, uint32_t> seen_[5];         // logs, drops, creatures, people and vessels, as last looked at
    // What is on the move, or was a moment ago: once for everybody.
    struct Walker { float pos[3] = {0, 0, 0}; double t = 0.0; int cuts = 0; float quiet = 0.0f; bool here = false; uint32_t on = 0; };
    struct Mover { Place p; double t = 0.0; float at[2] = {0, 0}; };   // `at`: in the world, whatever `p` is on
    std::map<Which, Walker> walkers_;
    std::vector<Mover> movers_;
    std::map<int, Saying> saying_;
    std::set<int> jumped_;                                   // of those here, since last time
    int era_ = 0;                                            // of the world: on every Place::cuts, so nothing crosses from one to the next
    struct Beat { double was = -1.0, off = 0.0; } beats_[3]; // the creatures' steps, the bodies' and the vessels', on time()
    double time_ = 0.0;
    float since_ = 0.0f;
};

}  // namespace server
}  // namespace engine

#endif
