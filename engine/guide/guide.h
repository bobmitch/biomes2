// ---------------------------------------------------------------------------
// Aetos Dios's VISITS (docs/adr-022-guide-and-hermit.md decision 4): the
// eagle is a visitor, not a creature. He exists for the length of a visit,
// flies, and is about one player; progression.lua asks for a visit
// (guide.visit) and hears when it has been heard (on_guide_done). No GPU and
// no engine globals: what he needs to know about the world comes through
// `World`, so --guide-test drives the same code the window does.
//
// A visit, in order:
//   WAITING   queued; he comes once its delay is up and the player is on
//             foot, out of the water, under open sky, not in a fight -- and,
//             for a visit that is not a night one, in daylight
//   ARRIVING  he appears high and far BEHIND the camera, so he is not seen
//             popping in, and flies to a circle over the player
//   CIRCLING  round the player, coming down, until a landing spot is found:
//             dry, level, clear, in the player's view, 4-8 m off. Where none
//             can be (the player indoors, in a cave, swimming, fighting) he
//             circles on, and tries again every few seconds
//   LANDING   a glide to a point behind and above the spot, then down its
//             line, flaring over the last metres
//   PERCHED   he faces the player and waits. E within listen_m starts the
//             visit's conversation; heard to its end, he leaves. IGNORED, he
//             FOLLOWS: further than follow_m off, he takes off, flies to the
//             player and lands beside them again
//   LEAVING   he takes off and climbs away, and is gone after leave_s
// ---------------------------------------------------------------------------
#ifndef ENGINE_GUIDE_GUIDE_H
#define ENGINE_GUIDE_GUIDE_H

#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace engine {
namespace progress { class DialogueTable; }
namespace guide {

struct VisitDef {
    std::string id;
    std::string conversation;    // dialogue.json's
    bool night = false;          // may he come in the dark
    float delay_s = 5.0f;        // after it is asked for, at the earliest
};

struct Flight {
    float arrive_m = 220.0f, arrive_up_m = 90.0f;  // where he appears, behind the camera
    float cruise = 13.0f;          // m/s
    float glide = 9.0f;            // the approach's speed, before the flare
    float circle_r = 22.0f, circle_up = 14.0f;
    float land_min = 4.0f, land_max = 8.0f;
    float follow_m = 100.0f;       // ignored further than this, he follows
    float listen_m = 10.0f;        // E works this near
    float retry_s = 2.0f;          // between looks for a landing spot
    float leave_s = 18.0f;         // flying away, then gone
    float flap_hz = 2.2f;
    float turn = 1.6f;             // rad/s in the air
};

class GuideTable {
public:
    // game/data/guide.json's `flight` and `visits`; `dialogue` (may be null)
    // checks each visit's conversation. False and `error` on anything
    // refused; a missing file is refused too.
    bool load(const char* path, const progress::DialogueTable* dialogue, std::string& error);
    const VisitDef* find(const std::string& id) const;
    const Flight& flight() const { return flight_; }
    size_t size() const { return visits_.size(); }

private:
    std::vector<VisitDef> visits_;
    Flight flight_;
};

// What the guide asks of the game.
struct World {
    // The player's feet and the camera's HORIZONTAL forward (unit); false
    // when there is no body (a flying camera): he holds where he is.
    std::function<bool(float feet[3], float fwd[3])> player;
    // On foot, out of the water, under open sky, not in a fight.
    std::function<bool()> can_come;
    std::function<bool()> daylight;
    // The ground's height at (x, z), the EDITED surface.
    std::function<float(float x, float z, float from_y)> ground;
    // A spot to land on near the player: false if none.
    std::function<bool(const float feet[3], const float fwd[3], const Flight& f, float out[3])> landing_spot;
};

class Guide {
public:
    enum class State { Waiting, Arriving, Circling, Landing, Perched, Leaving };
    static const char* state_name(State s);

    void set_table(const GuideTable* t) { table_ = t; }
    // Queue a visit (one of each id at a time). False and `why` for an id
    // the table has not got, or one already queued or under way.
    bool visit(int player, const std::string& id, std::string& why);
    bool queued(const std::string& id) const;
    void clear();   // a new session: no eagle, no queue

    void update(float dt, const World& w);
    // The visit's conversation was heard to its end: he leaves, and the
    // visit is done (take_done).
    void heard();
    // Visits heard since the last call, for on_guide_done.
    std::vector<std::pair<int, std::string> > take_done();

    // --- what the window draws and asks ------------------------------------
    bool active() const { return active_; }        // a visit is under way
    bool visible() const { return active_ && state_ != State::Waiting; }
    State state() const { return state_; }
    const std::string& visit_id() const { return cur_.id; }
    const std::string& conversation() const { return cur_.conversation; }
    int player() const { return cur_player_; }
    const float* pos() const { return pos_; }     // his feet
    float yaw() const { return yaw_; }
    float pitch() const { return pitch_; }
    float roll() const { return roll_; }
    // BirdAnimator's pose for this frame.
    int pose() const { return pose_; }
    // Whether a player standing at `feet` may listen (perched, near).
    bool can_listen(const float feet[3]) const;
    const float* landing() const { return spot_; }

    // Instruments, for the tests.
    int landings() const { return landings_; }
    int follows() const { return follows_; }
    float state_time() const { return state_t_; }
    const float* arrived_from() const { return from_; }

private:
    struct Queued { int player; VisitDef def; float wait; };
    void start(const Queued& q, const float feet[3], const float fwd[3]);
    void set_state(State s) { state_ = s; state_t_ = 0.0f; }
    // Steer towards `target` at `speed`, turning at most `turn` rad/s and
    // climbing or sinking at most `vz` m/s; sets yaw, pitch and roll.
    void fly_to(const float target[3], float speed, float dt, float vz);
    void take_off(bool follow);

    const GuideTable* table_ = nullptr;
    std::deque<Queued> queue_;
    std::vector<std::pair<int, std::string> > done_;
    bool active_ = false;
    VisitDef cur_;
    int cur_player_ = 0;
    State state_ = State::Waiting;
    float state_t_ = 0.0f, retry_ = 0.0f;
    float pos_[3] = {0, 0, 0}, from_[3] = {0, 0, 0};
    float yaw_ = 0.0f, pitch_ = 0.0f, roll_ = 0.0f, speed_ = 0.0f;
    float circle_a_ = 0.0f;
    float spot_[3] = {0, 0, 0}, entry_[3] = {0, 0, 0};
    bool entered_ = false, follow_ = false, heard_ = false;
    int pose_ = 0;
    int landings_ = 0, follows_ = 0;
    float away_[3] = {0, 0, 0};      // leaving: the way out
};

}  // namespace guide
}  // namespace engine

#endif
