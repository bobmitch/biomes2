// ---------------------------------------------------------------------------
// WHOEVER KEEPS THE WORLD, AND THOSE WHO HAVE JOINED IT (docs/adr-036-multiplayer.md phases
// 4 to 6): letting them in and out, where each of them is, what they are told that is no part
// of the world itself (a save, the night, a line to read, a ping, lightning), whom creatures
// hear and see in them, what they come upon. One thing, for the game of somebody who hosts
// and for the server with nobody at it.
//
// The world's own keeper steps it, and says here what only it can: that somebody new has
// a place among the players (`enter`), and what there is to read or to write down.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_COMPANY_H
#define ENGINE_SERVER_COMPANY_H

#include "engine/player/player.h"
#include "engine/server/feed.h"
#include "engine/server/logs.h"
#include "engine/server/party.h"

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace engine {
class PhysicsWorld;
namespace progress { class Progression; struct SiteInfo; class WorldClock; }
namespace server {
class Story;

class Company {
public:
    // All of it outlives this.
    struct World {
        GameWorld* world = nullptr;
        PhysicsWorld* physics = nullptr;
        Simulation* sim = nullptr;
        build::Structures* builds = nullptr;
        Mining* mining = nullptr;
        build::Rafts* vessels = nullptr;
        const player::ItemTable* items = nullptr;
        progress::WorldClock* clock = nullptr;
        Host* host = nullptr;
        Link* link = nullptr;
        Feed* feed = nullptr;
        Looks* looks = nullptr;
        LentLogs* lent = nullptr;
        Story* story = nullptr;
        progress::Progression* script = nullptr;
        const bool* script_on = nullptr;             // the story is told here
        const std::vector<progress::SiteInfo>* sites = nullptr;
        std::vector<player::Player*>* players = nullptr;     // everybody, whoever moves them
        int me = 0;                                  // the one at this machine, 0 nobody
    };
    // The host's end of everything that is asked and told, joined up over `players`.
    void wire(const World& w);

    // --- what only the keeper knows. Any may be left out ------------------------------------
    std::function<void(player::Player&)> enter;      // he is to be one of `players` from here
    std::function<void(player::Player&)> leave;      // ... and is not any more. Not set: drop()
    std::function<void(const std::string&)> say;     // for whoever is at this machine to read
    std::function<void(const std::string&)> note;    // for the log
    std::function<void(player::Player&, const std::string&)> tell;   // a line for one of them; not set: `said`
    std::function<void()> left;                      // somebody has, of their own accord: the world is to be kept
    std::function<void(int abed, int wanted, bool passing)> night_told;
    std::function<void()> night_passes;              // the clock goes to the morning
    std::function<bool(uint32_t bed)> can_sleep;     // not set: by the rules in night.h
    std::function<void(int player, const float at[3])> pinged;

    // --- those at other machines ---------------------------------------------------------------
    Party party;
    std::vector<std::unique_ptr<player::Player> > joined;
    // `at` as Party::open has it. The welcome's run and book are filled in here.
    bool open(const std::string& at, const Terms& ours, Welcome w, std::string& err);
    void close();                                    // everybody told what there was to tell first
    // What they ask is theirs to ask, and not this machine's for them.
    bool asks_for_himself(const player::Player& p) const;
    player::Player* of(int id) const;
    // Out of the world: whoever's he is, with all that was on its way to him.
    void drop(player::Player& p);

    // This world, for as long as it goes on without a break (Welcome::run).
    uint64_t run();
    void rewound();                                  // it has gone back to a save
    void saved();                                    // it has just been saved, as it is now
    void drain(float most_s);                        // what they have been told reaches them, or so long goes by
    void bolt(float x, float z);                     // lightning the story calls down: one bolt, seen by all

    // A frame of the wall's clock: lines, letting in, the night, what there is to say.
    void frame(float dt);
    // After what has arrived is served: where everybody is.
    void elsewhere();
    // `dt` of play: what creatures hear and see of them, and what they come upon.
    void senses(float dt);
    // The sites near somebody, whoever moves them, that they had not come upon.
    void come_upon(player::Player& p);
    float discover_m = 100.0f, look_step_m = 4.0f;   // map.json's

    int  lying() const;                              // how many are in bed
    const std::string* my_name = nullptr;            // the one at this machine

private:
    void nights(float dt);
    void words();
    float light_on(const player::Player& p) const;

    World w_;
    uint64_t run_ = 0;
    int night_[3] = {0, 0, 0};
    std::set<int> lay_;
    std::map<int, float> pings_;                     // seconds until the next of each is passed on
    struct Sense { float lux = 0.0f, look_again = 0.0f, act_t = 0.0f, peak = 0.0f; int act = 0; bool air = false; };
    std::map<int, Sense> senses_;
};

// A number nobody else has had: a character's own, a world's book.
uint64_t any_number();

}  // namespace server
}  // namespace engine

#endif
