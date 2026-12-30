// ---------------------------------------------------------------------------
// WHAT MOVES, as a player is told of it (docs/adr-036-multiplayer.md phase 3):
// creatures, logs that fall or roll, drops in flight, and other people. A PLACE
// (messages.h) is one moment of one of them. The newest is all that counts, so
// they are sent once and never again (Link::cast), and what is lost is made good by
// the next.
//
// WHAT GOES WHICH WAY. That a thing is there, what it is, its health and stars, that
// it bleeds or burns, that it died, and WHERE IT STANDS WHEN IT IS STILL are events:
// they must arrive, and are said once. Where it is on its way, its facing, its speed
// and the blow it is making are places. Both say WHEN, on the host's clock of play,
// and both go into one line of moments here, so it does not matter which came first
// or what was lost between them: a thing's last place on its way and the place it
// lies are two moments of one path.
//
// WHAT IS DRAWN IS THE PAST, kPast ago by how often a thing is sent: between two
// moments that have come, never past the last and never guessed at. Each thing has a
// clock of its own. Where nothing has come in time that stands, the thing with it, and
// then runs up to half as fast again until it has caught up: it is late, but it only
// ever goes where the host had it and by the way it went, at no more than half as
// fast again. One that was PUT somewhere (Place::cuts), or not heard of for kLost, is
// there at once with nothing between.
//
// WHAT A PERSON IS AT (Act) is one of those too, with a clock of its own: seen begun at the
// moment it began, between two places or not, and going on by itself from there.
//
// SOMEBODY ON A VESSEL is told of as they stand ON HER (Place::on), so two moments of them
// can be gone between only where both are on the same: from her onto the land there is no
// way that anybody could work out, and none is. What is drawn is put right gently by
// whoever has both to see (picture.h, People::decks).
//
// Two ends here: `Tracks`, what a player's machine keeps of all it hears of, and
// `Bodies`, what the host keeps of where people say they are, and of what they say they
// look like. `Voice` is what a person's own machine says it with.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_PLACES_H
#define ENGINE_SERVER_PLACES_H

#include "engine/server/messages.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <utility>
#include <vector>

namespace engine {
namespace server {

// How often a place is sent, seconds, and how long ago it is then drawn: three of the
// first, so that one lost is not seen; two and a bit of the rest.
const float kPace[4] = {0.05f, 0.1f, 0.2f, 1.0f};
const float kPast[4] = {0.15f, 0.25f, 0.45f, 2.2f};
// ... and as much more as a bad line has shown it needs, at most.
const float kMostSlack = 0.2f;
// One that has stopped is said to be where it is for this long, in case the word that
// it has is lost.
const float kTail = 0.3f;
const float kLost = 1.0f;
// Somebody not heard of for this long is not there: they say so once a second.
const float kAway = 8.0f;

// WHAT THE OTHER END'S CLOCK SAYS NOW, from what came with its stamp on it. The one
// that was least delayed is the nearest to the truth: the clock kept is the other's as
// of the shortest road, and what took longer is late by that. Of the last few seconds: a
// host whose game stood for half a second (a save) has a clock half a second behind for
// good, and everything told would come too late to be drawn.
class ClockGuess {
public:
    void hear(double when, double here);
    void run(double here);                         // time passes here
    bool any() const { return any_; }
    double now(double here) const { return here + shown_; }
private:
    double best_ = 0.0, shown_ = 0.0, at_ = 0.0;
    bool any_ = false;
    int  low_ = 0;                                 // in a row that were seconds behind it
    // The best of the last few seconds, in two halves, and since when the later one runs.
    double half_[2] = {0.0, 0.0}, since_ = 0.0;
    int    heard_[2] = {0, 0};
};

class Tracks {
public:
    using Key = std::pair<int, uint64_t>;          // Place::Of, and which

    void hear(const Places& p);
    // One moment of a thing, or its end, as an event had it.
    void told(const Place& p, double when);
    void gone(Place::Of of, uint64_t key, double when, bool died);
    void update(float dt);
    void clear() { const auto o = ours; *this = Tracks(); ours = o; }

    struct Seen {
        Place p;                                   // `lands` and `stagger` as of the moment it is drawn at
        double at = 0.0;                           // that moment, on the host's clock
        double said = 0.0;                         // when the word is from that has it there: at that moment or before
        float gap = 0.0f;                          // seconds between the two moments it is drawn between, 0 at one
        bool cut = false;                          // it was put here since the last update: draw nothing between
    };
    // Where to draw it now. False: it is not there, or not yet, or no longer.
    bool drawn(Place::Of of, uint64_t key, Seen& out) const;
    // The next word of it past the moment it is drawn at. False if none has come, or it is its end.
    bool next(Place::Of of, uint64_t key, Place& p, double& when) const;
    // It is known of, and is not there yet at the moment that is drawn.
    bool coming(Place::Of of, uint64_t key) const;
    // The moment drawn just now, of what is told of most often: when what is said to
    // happen THEN is to be seen.
    double shown_now() const { return now() - double(kPast[0]) - double(slack_); }
    // It died there, and has been drawn to its end.
    bool died(Place::Of of, uint64_t key) const;
    // Every one there is anything to say of.
    std::vector<Key> all() const;
    // The newest that is known of it, whatever is drawn. False if nothing is.
    bool newest(Place::Of of, uint64_t key, Place& p, double& when) const;
    double now() const { return clock_.now(here_); }
    // One that this machine moves is not heard of, which is no fault of the line's.
    std::function<bool(const Key&)> ours;
    float slack() const { return slack_; }

    struct Tally { uint64_t heard = 0, late = 0, stalls = 0, cuts = 0; } tally;

private:
    struct Moment { double t = 0.0; Place p; bool end = false, died = false, held = false; };
    struct Track {
        std::deque<Moment> m;                      // in order; the first is at or before `at`
        double at = -1.0e30;
        bool set = false, cut = false, dry = false;
        double ended = -1.0;                // when its end was first drawn, here
    };
    void add(const Key& k, const Moment& m, bool sure);
    // The two it is drawn between: `a` the last at or before its clock.
    static size_t before(const Track& t);
    static bool jumps(const Moment& a, const Moment& b);
    // What a person is at, at a moment between the two (`b` null: after the last).
    static void at_what(const Moment& a, const Moment* b, double at, Place& p);

    std::map<Key, Track> tracks_;
    ClockGuess clock_;
    double here_ = 0.0;
    float slack_ = 0.0f;
};

// A BODY'S OWN END OF IT: when it is time to say where it is.
class Saying {
public:
    // `p` filled in but for `pace`, `still` and `ago`. True if it is to be sent now.
    bool due(Place& p, float dt);
private:
    Place last_;
    float since_ = 1.0e9f, still_ = 0.0f;
};

// WHAT A PERSON'S OWN MACHINE SAYS OF THEM: where their body is and what it is at, over
// and over, and what it is drawn from whenever that has changed. Both by one clock.
class Voice {
public:
    void me(const Place& p) { me_ = p; have_me_ = true; }
    void look(const PersonState& s) { look_ = s; have_look_ = true; }
    // The vessel they steer, as she was when the last frame ended; none, and she is no longer
    // theirs to speak of.
    void vessel(const Place& p) { hers_ = p; have_hers_ = true; }
    void no_vessel() { have_hers_ = false; }
    // ... and every log that is theirs to move (logs.h).
    void logs(const std::vector<Place>& all) { logs_ = all; }
    std::function<void(const Places&)> say;
    // Has to arrive. False: it could not be asked, and is to be said again.
    std::function<bool(const PersonState&, double when)> tell;
    void again() { told_any_ = false; }            // what was told may be lost: once more
    void update(float dt);
    double here() const { return here_; }          // its clock, which what it says is stamped by
private:
    Place me_;
    PersonState look_, told_;
    Place hers_;
    bool have_me_ = false, have_look_ = false, told_any_ = false, have_hers_ = false;
    Saying saying_, saying_hers_;
    std::vector<Place> logs_;
    std::map<uint64_t, Saying> saying_logs_;
    float since_ = 0.0f;
    double here_ = 0.0;
};

// WHERE PEOPLE ARE, as each one's machine says (decision 3). It is believed unless it
// is absurd: nobody runs, rides or falls as fast as kFastest. What is refused is not
// handed on, and they stay where they were last believed to be.
// What they look like is kept as of the same clock, so the host draws them as their own
// friends do: as they were at one moment, a moment ago.
class Bodies {
public:
    static constexpr float kFastest = 25.0f;       // m/s over the ground: a dodge off a ship is under 20
    static constexpr float kFalling = 90.0f;       // ... and up or down
    static constexpr float kSlack = 2.0f;          // metres on top, for a shove
    static constexpr float kDeckSlack = 14.0f;     // ... and more, stepping onto a vessel or off her
    static constexpr float kLogFastest = 15.0f, kLogFalling = 40.0f, kLogSlack = 0.5f;   // a log

    // They say so; `here` is the host's clock of play. Of themselves, and of the vessel they
    // steer, which is believed by the same rule.
    void take(int player, const Places& p, double here);
    // Whose she is, and where a place on her is in the world (build/raft.h, Rafts::deck).
    // Neither set, there are no vessels.
    std::function<bool(int player, uint32_t vessel)> steers;
    std::function<bool(uint32_t vessel, const float on[3], float world[3])> deck;
    // Somebody has taken her, who is there: and given her back.
    void take_helm(uint32_t vessel, const Place& there, double here);
    void leave_helm(uint32_t vessel) { vessels_.erase(vessel); }
    // The same of a LOG they have hold of. `could`: what else is asked of a place of one before
    // it is believed, `said` being when it was there by their clock.
    std::function<bool(int player, uint64_t log)> holds;
    std::function<bool(uint64_t log, const Place& p, double said)> could;
    void take_log(uint64_t log, const Place& there, double here);
    void leave_log(uint64_t log) { logs_.erase(log); }
    bool log_at(uint64_t log, Place& p, double& when) const;       // false: not a word of it yet
    bool log_drawn(uint64_t log, Tracks::Seen& at) const;
    double log_heard(uint64_t log) const;                          // when the last word believed came, by ours
    // As `at` and `drawn` have a person.
    bool vessel_at(uint32_t vessel, Place& p, double& when) const;
    bool vessel_drawn(uint32_t vessel, Tracks::Seen& at) const;
    // A place in the world, x, y and z, wherever it was given. False: on a vessel there is not.
    bool world(const Place& p, float at[3]) const;
    void run(double here);
    // The host has put them somewhere, or knows they will be (they woke in their bed):
    // the next place they give is believed, and drawn with nothing between.
    void let_jump(int player) { seats_[player].jump = true; seats_[player].to_known = false; }
    // ... or their own machine has, there: only a place near it is, and until one has come
    // those from before go on as they were.
    void let_jump(int player, const float at[3]);
    void forget(int player) { seats_.erase(player); }
    // Where they were last, and when on the host's clock. False if they never said.
    bool at(int player, Place& p, double& when) const;
    // How they look since `when` by their clock. By the host's, that is what it returns.
    double look(int player, const PersonState& s, double when, double here);
    // Where to draw them now, and as what. False: they are not there to be drawn yet.
    bool drawn(int player, Tracks::Seen& at, PersonState& is) const;

    struct Tally { uint64_t taken = 0, absurd = 0; } tally;
private:
    struct Seat {
        ClockGuess clock;
        Place last;
        float at[3] = {0, 0, 0};                   // ... in the world, as it was then
        double said = 0.0, when = 0.0, came = 0.0; // by their clock, by ours, and when it came
        double spare = 0.5;                        // seconds more than have passed here that they may say it took
        float shoved = 0.0f, stepped = 0.0f;       // ... and metres off their slack used up, which come back in a second
        bool any = false, jump = false, to_known = false;
        float to[3] = {0, 0, 0};                   // where they are to be, if that is known
        int cuts = 0;
        Tracks seen;                               // by their clock
        std::deque<std::pair<double, PersonState> > looks;   // since when, by theirs
        double looked = 0.0;                       // the last of them by the host's
    };
    double ours(const Seat& s, double theirs, double here) const;
    struct Rule { float fastest = kFastest, falling = kFalling, slack = kSlack; std::function<bool(double said)> could; };
    void take(Seat& s, const Place& q, double when, double here, const Rule& rule);
    std::map<int, Seat> seats_;
    std::map<uint32_t, Seat> vessels_;
    std::map<uint64_t, Seat> logs_;
    double ran_ = -1.0;
};

}  // namespace server
}  // namespace engine

#endif
