// ---------------------------------------------------------------------------
// THE HOST'S END OF THE QUEUE (docs/adr-036-multiplayer.md decisions 4 and 6): what
// a player asks to do to the world is checked here, done once by the simulation,
// and answered. The asker's machine has said who and where; this checks that the
// thing is still there and that they could have reached it, and trusts the rest,
// as friends are trusted (what their skill and their axe make of the blow, and
// what is in their bag, which is theirs).
//
// WHEN: what has arrived is served between two steps, never in the middle of one
// (link.h), each player's in the order they asked, whatever order it came in. One
// that comes twice is done once: its answer is kept, and given again.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_HOST_H
#define ENGINE_SERVER_HOST_H

#include "engine/props/drops.h"
#include "engine/server/messages.h"
#include "engine/server/night.h"

#include <functional>
#include <map>
#include <vector>

namespace engine {
class GameWorld;
class Mining;
namespace build { class Rafts; class Structures; }
namespace server {
class Simulation;
class Story;
class LentLogs;

// How far behind its player a request may be, metres: they and what they reached
// for have both moved since they asked.
const float kBehind = 4.0f;
const size_t kAhead = 64;                 // requests one player may have waiting for an answer
// A player at another machine may have this much done for him at once, and kEarns more each
// second; most things asked cost one, and what is dear to do some more (host.cpp).
const float kPurse = 150.0f, kEarns = 60.0f;

class Host {
public:
    // All of them outlive this.
    void init(GameWorld& world, Simulation& sim, build::Structures& builds, Mining& mining) {
        world_ = &world; sim_ = &sim; builds_ = &builds; mining_ = &mining;
    }
    // THE VESSELS (docs/adr-023; build/raft.h). Without them nobody launches one.
    void set_vessels(build::Rafts& v) { vessels_ = &v; }
    // THE LOGS OTHERS HAVE HOLD OF (logs.h). Without it nobody else moves one.
    void set_logs(LentLogs& l) { logs_ = &l; }
    // THE STORY (story.h). Without it nobody talks and no shrine answers.
    void set_story(Story& s) { story_ = &s; }
    // Somebody has put up a piece.
    std::function<void(int player, int type, const float at[3])> placed;
    // Somebody at another machine has the tiller now, or (`player` 0) nobody has.
    std::function<void(uint32_t vessel, int player)> helmed;
    // She has struck land, for so much: theirs at the tiller to have seen.
    std::function<void(uint32_t vessel, const float at[3], float damage)> rammed;
    // Whether anybody but this player is on her.
    std::function<bool(uint32_t vessel, int but)> crewed;
    // Where the host last had a player. `at` is where they do things from: their
    // feet, or a flying camera.
    struct Body { float feet[3] = {0, 0, 0}, at[3] = {0, 0, 0}; float radius = 0.35f; };
    std::function<bool(int player, Body&)> body;           // false: nobody by that id
    std::function<float()> frame_time;                     // the clock a struck tree shakes by
    // How a player looks since `when`, by the clock their places are stamped with.
    std::function<void(int player, const PersonState&, double when)> look;
    // Their machine has put them there, and it stands to reason: they are to be believed there.
    std::function<void(int player, const float at[3])> woke;
    // THE NIGHT (night.h). Whether that bed can be slept in now is asked of whoever has a
    // sky to see the sun go down in. Neither set, nobody sleeps, and nobody points.
    std::function<bool(uint32_t bed)> can_sleep;
    Night night;
    std::function<void(int player, const float at[3])> pinged;
    float start[3] = {0, 0, 0};                            // where somebody with no bed wakes
    // Whatever anybody asks for, before it is done and after (onlook.h). Neither need be set.
    std::function<void(const Request&)> asked;
    std::function<void(const Request&, const Answer&)> did;
    std::function<void(const Answer&)> answered;           // every answer as it is given (a test's to look at)

    // One has arrived. Answers now ready, this one's and any it was holding up. `far_off`: from
    // another machine, which may be anybody's: it is served no more of them than it can afford
    // (kPurse). What it cannot is not answered, so it is asked again.
    void receive(const Request& q, std::vector<Answer>& out, bool far_off = false);
    void tick(float dt);                   // seconds go by, for those purses
    // WHAT ONE WORLD CAN HOLD, for a server strangers may come to. 0: no limit.
    struct Limits {
        bool tools = true;                 // the jackhammer, a testing tool, digs
        int  pieces = 0, pieces_near = 0;  // built in all, and within 8 m
        int  lying = 0, graves = 0;        // drops, thrown things and graves
    } limits;
    // What a player was let in as: they are not to go by another name. Not set, whatever they say.
    std::function<std::string(int player)> named;
    // Do it and say what came of it, with no thought for order or for twice.
    Answer answer(const Request& q);
    void forget(int player);               // they have left

    // A CHEST IS FREE AGAIN however whoever had it open went: shut, gone (`forget`), dead or
    // walked off, or not heard from for kChestSilent, which is sooner than a line that has
    // gone quiet is given up. Once a step.
    void tend(float dt);
    static constexpr float kChestSilent = 8.0f, kChestAgain = 2.0f;   // ... and how often they say they still have it

    // What has been picked up flies to whoever it is for, a bit more of the way;
    // for one that has reached them, `tell` has their machine asked what fits.
    void carry(float dt, const std::vector<Drops::Target>& to, const std::function<void(int player, const Event&)>& tell);

    // The last request of theirs that has been done, 0 none: they are done in their order.
    uint32_t done(int player) const { const auto s = seats_.find(player); return s == seats_.end() ? 0 : s->second.next - 1; }

    struct Tally { uint64_t done = 0, refused = 0, again = 0, early = 0, unpaid = 0; } tally;

private:
    struct Seat {
        uint32_t next = 1;                 // the request to do next
        std::map<uint32_t, Request> early; // ... and those that came before it did
        std::map<uint32_t, Answer> given;  // the last ones, for one asked again
        float purse = kPurse, buried = 0.0f;   // ... and seconds until they may lay another grave
    };
    std::map<int, Seat> seats_;
    GameWorld* world_ = nullptr;
    Simulation* sim_ = nullptr;
    build::Structures* builds_ = nullptr;
    Mining* mining_ = nullptr;
    build::Rafts* vessels_ = nullptr;
    Story* story_ = nullptr;
    LentLogs* logs_ = nullptr;

    bool reaches(const Request& q, const float at[3], float reach) const;
    bool crowded(size_t more) const;       // there is no room on the ground for so many
    float longest() const;                 // the longest reach of anything swung
    Why strike_creature(const Request& q, const Body& b, Answer& r);
    Why strike_wood(const Request& q, const Body& b, Answer& r);
    Why strike_sapling(const Request& q, const Body& b, Answer& r);
    Why strike_ore(const Request& q, const Body& b, Answer& r);
    Why strike_piece(const Request& q, const Body& b, Answer& r);
    Why dig(const Request& q, const Body& b, Answer& r);
    Why place(const Request& q, const Body& b, Answer& r);
    Why take_down(const Request& q, const Body& b, Answer& r);
    Why pick_up(const Request& q, const Body& b, Answer& r);
    Why take(const Request& q, const Body& b, Answer& r);
    Why pick_plant(const Request& q, const Body& b, Answer& r);
    Why take_round(const Request& q, const Body& b, Answer& r);
    Why take_grave(const Request& q, const Body& b, Answer& r);
    Why set_down(const Request& q, const Body& b, Answer& r);
    Why toss(const Request& q, const Body& b, Answer& r);
    Why chest(const Request& q, const Body& b);
    Why store(const Request& q, Answer& r);
    void shut(int player);                 // whichever they have open
    float draws_from() const;              // how far off a chest may be to make things out of
    Why fire(const Request& q, const Body& b, Answer& r);
    Why cook(const Request& q, const Body& b, Answer& r);
    Why looks(const Request& q);
    Why wake(const Request& q);
    Why sleep(const Request& q, const Body& b);
    Why judge(const Request& q, const Body& b);
    Why grave(const Request& q, const Body& b, Answer& r);
    Why throws(const Request& q, const Body& b, Answer& r);
    Why launch(const Request& q, const Body& b, Answer& r);
    Why helm(const Request& q, const Body& b);
    Why shove(const Request& q, const Body& b);
    Why ram(const Request& q, Answer& r);
    Why haul(const Request& q, const Body& b, Answer& r);
    void cost_of(int type, float fuel_left, Answer& r) const;
    struct Open { int player = 0; float left = 0.0f; };
    std::map<uint32_t, Open> open_;        // the chests somebody has open
    std::map<int, std::string> names_;     // as they last said how they look
};

}  // namespace server
}  // namespace engine

#endif
