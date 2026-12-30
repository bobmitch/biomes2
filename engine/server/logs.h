// ---------------------------------------------------------------------------
// WHOSE A FELLED LOG IS TO MOVE (docs/adr-036-multiplayer.md decision 1; phase 5). The
// host's, till somebody at another machine is AT it: walks into it, leans on it, stands on
// it or swims against it. From that moment it is moved by THEIR machine, by the physics they
// play in, so it answers them at once; and they say where it goes, as they do of their own
// body. The host believes that of them alone, within limits, and has his own body of it go
// there, so that whatever it meets in his world it meets. Its health, its splitting, its wood
// and what it does to anything are his throughout.
//
// HANDED OVER. Asked for (Ask::Hold) as it is touched, and moved here without waiting for the
// answer: refused, it is eased back to where the host has it. Given back when it has been left
// alone and lies still or floats, or is left behind; and taken back when no word that can be
// believed has come of it for kSilent, or whoever had it has gone.
//
// TWO AT ONE LOG. Whoever is at it first keeps it for as long as they are; what anybody else
// puts into it is sent on to them (Ask::Lean, Tell::Lean), an impulse, so both push it. Once
// they have stepped away from it, it is the next one's who touches it. The host's own player
// is one of these: while they are at a log nobody is given it.
//
// ONE PUSHED INTO ANOTHER takes hold of that too, for the same person: what they push moves
// what it runs into, on the one machine.
//
// `LentLogs` is the host's end, `OwnLogs` a guest's. Neither knows a window.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_LOGS_H
#define ENGINE_SERVER_LOGS_H

#include "engine/server/places.h"

#include <cstdint>
#include <functional>
#include <map>
#include <vector>

namespace engine {
class PhysicsWorld;
class TreeFelling;
struct TreeGpuInstance;
namespace server {

const int   kMostLogs = 12;              // one person has hold of
const float kAtLog = 1.6f;               // metres from their middle to its bark: they are at it
const float kLogLeft = 24.0f;            // ... and further off than this it is left behind

class LentLogs {
public:
    // All of them outlive this. `sea`: its level.
    void init(TreeFelling& wood, PhysicsWorld& physics, Bodies& bodies, float sea);
    std::function<float(float x, float z)> bed;                    // the generated ground, which is where the sea is deep
    // Where somebody at another machine is, their feet. False: nobody.
    std::function<bool(int player, float feet[3])> where;
    std::function<void(int player, const Event&)> tell;

    // What is asked (host.h). `feet`: where they were last seen.
    Why hold(const Request& q, const float feet[3]);
    Why lean(const Request& q, const float feet[3]);
    // The players of THIS machine are against these (PhysicsWorld::met), `dt` since the last time.
    void here(float dt);
    // A frame of it, before the bodies' steps. `now`: the clock the bodies are heard by.
    void step(float dt, double now);
    void forget(int player);

    size_t lent() const { return lent_.size(); }
    struct Tally { uint64_t lent = 0, taken_back = 0, silent = 0, refused = 0, flung = 0, leans = 0; } tally;
    static constexpr float kSilent = 4.0f;

private:
    struct Lent {
        int player = 0;
        // As of the last place believed: its middle, the energy it had there, and how much more
        // than that they may yet have put into it.
        bool   any = false;
        float  mid[3] = {0, 0, 0};
        double said = 0.0, energy = 0.0, spare = 0.0;
    };
    bool could(uint64_t log, const Place& p, double said);
    void back(uint64_t log, const float* pos, const float* rot, const float* vel, const float* spin);
    float off(uint64_t log, const float feet[3]) const;            // from them to its bark
    bool pushed(uint64_t log, const float impulse[3], const float at[3]);

    TreeFelling* wood_ = nullptr;
    PhysicsWorld* physics_ = nullptr;
    Bodies* bodies_ = nullptr;
    float sea_ = 0.0f;
    bool in_sea(const float mid[3], float r) const;
    double now_ = 0.0;
    std::map<uint64_t, Lent> lent_;
    std::map<uint64_t, double> at_;                                // the players here were last at it
    struct Leaning { float j[3] = {0, 0, 0}, at[3] = {0, 0, 0}; float since = 1.0f; };
    std::map<uint64_t, Leaning> leaning_;                          // ... on somebody else's
    std::map<int, float> strength_;                                // N s they may yet be told to push with
};

class OwnLogs {
public:
    void init(TreeFelling& wood, PhysicsWorld& physics, int me);
    // Where it is said to be, for drawing it.
    std::function<bool(uint64_t log, Tracks::Seen&)> told;
    // Asked of the host; the hand it is done with is for this to fill in.
    std::function<void(Request, const std::function<void(const Answer&)>&)> ask;
    std::function<double()> moment;                                // the host's clock, as it is had here

    // A frame, after the player's own step and before the bodies': `feet` null, they have no
    // body and are at nothing.
    void frame(float dt, const float* feet);
    // After each step of the bodies.
    void step(float dt);
    // Somebody else has pushed one of these.
    void leant(const Event& e);
    // What the host is to be told of where they are.
    void places(std::vector<Place>& out) const;
    // It is moved here, and where it is drawn. False: it is where it is said to be, or has no body.
    bool ours(uint64_t log) const { const auto it = logs_.find(log); return it != logs_.end() && it->second.free; }
    bool drawn(uint64_t log, float pos[3], float rot[4]) const;
    // The picture's wood with every log at its own body, which has moved since it was made.
    void draw(const std::vector<uint64_t>& keys, std::vector<TreeGpuInstance>& wood) const;
    void clear();

    size_t held() const { size_t n = 0; for (const auto& l : logs_) n += l.second.free ? 1 : 0; return n; }
    struct Tally { uint64_t asked = 0, refused = 0, given = 0, lost = 0, leans = 0; float worst = 0.0f; } tally;   // `worst`: metres eased away at once

private:
    enum class Is : uint8_t {
        Told,              // it goes where it is said to be
        Asked,             // hold of it has been asked for, and it is `free` or waits for the answer
        Mine,
        Back               // given back, and moved here till the host's word is of since then
    };
    struct Log {
        Is    is = Is::Told;
        bool  free = false;                                        // physics here moves it
        float left = 0.0f;                                         // seconds since they were at it
        float wait = 0.0f;                                         // ... till it may be asked for again
        bool  answered = false, word = false;                      // Back; Mine: the host has said so to all
        double when = 0.0;
        float waited = 0.0f;
        uint32_t turn = 0;                                         // which asking an answer is to
        float j[3] = {0, 0, 0}, at[3] = {0, 0, 0}, since = 1.0f;   // pushed, and not yet said
    };
    void touch(uint64_t key, Log& l);
    void run_into();
    void let_go(uint64_t key, Log& l);
    void follow(uint64_t key, Log& l);                             // it goes where it is said from now on
    uint64_t by_body(uint32_t body) const;

    TreeFelling* wood_ = nullptr;
    PhysicsWorld* physics_ = nullptr;
    int me_ = 0;
    float feet_[3] = {0, 0, 0};
    bool  here_ = false;
    uint32_t turns_ = 0;
    std::map<uint64_t, Log> logs_;                                 // those near enough to have a body
};

}  // namespace server
}  // namespace engine

#endif
