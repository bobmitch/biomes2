// ---------------------------------------------------------------------------
// WHOSE A VESSEL IS TO MOVE, on one machine (docs/adr-036-multiplayer.md decision 1 and
// phase 5; build/raft.h). The one its player steers is moved here; a guest has every other
// where the host says it is, and the host those his guests steer where they say.
//
// Taken and given back through the host (Ask::Helm). A guest who has let go of one goes on
// moving her himself till the host's word of her is younger than that: what it says until
// then is of where she was while he still had her, or before.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_HELM_H
#define ENGINE_SERVER_HELM_H

#include "engine/build/raft.h"
#include "engine/server/places.h"

#include <cmath>
#include <functional>
#include <unordered_map>

namespace engine {
namespace server {

class Helm {
public:
    // The vessel steered here, as the others are told of her. False: none is.
    static bool place(const build::Rafts& R, Place& p) {
        const build::Raft* r = R.find(R.aboard());
        if (!r) return false;
        p = there(*r);
        return true;
    }
    static Place there(const build::Raft& r) {
        Place p;
        float at[3];
        build::Rafts::place(r, at);
        p.of = Place::Of::Vessel;
        p.key = r.id;
        p.pos[0] = at[0];
        p.pos[2] = at[1];
        p.yaw = at[2];
        p.speed = std::hypot(r.vel[0], r.vel[1]);
        p.with = r.ladder;
        return p;
    }
    // What the host is told as she is given back.
    static void word(const build::Raft& r, Request& q) {
        float at[3];
        build::Rafts::place(r, at);
        q.ask = Ask::Helm;
        q.target = r.id;
        q.count = 0;
        q.point[0] = at[0];
        q.point[1] = 0.0f;
        q.point[2] = at[1];
        q.turn[0] = std::sin(0.5f * at[2]);
        q.turn[1] = std::cos(0.5f * at[2]);
        q.vel[0] = r.vel[0];
        q.vel[1] = 0.0f;
        q.vel[2] = r.vel[1];
        q.tier = r.ladder;
    }

    // A guest has asked to be rid of her; the host has answered, `now` on his clock; she is
    // his again.
    void left(uint32_t id) { back_[id] = Back(); }
    void heard(uint32_t id, double now) { const auto it = back_.find(id); if (it != back_.end()) { it->second.answered = true; it->second.when = now; } }
    void took(uint32_t id) { back_.erase(id); }

    // Every vessel not moved here is put where it is said to be: `told` has where each is to
    // be drawn. Before the vessels' own step.
    using Told = std::function<bool(uint32_t id, Tracks::Seen& at)>;
    void follow(build::Rafts& R, int me, const Told& told, float dt) {
        ids_.clear();
        for (const build::Raft& r : R.list()) ids_.push_back(r.id);
        for (uint32_t id : ids_) {
            const build::Raft& r = *R.find(id);
            if (id == R.aboard() || (!R.copy() && (r.helm == 0 || r.helm == me))) continue;
            Tracks::Seen s;
            const bool any = told(id, s);
            const auto back = back_.find(id);
            if (back != back_.end()) {
                Back& h = back->second;
                h.waited += dt;
                // By a word from since then: the last before it may be from long ago, since
                // nobody tells the one who steers her where she is.
                if (!r.sinking && h.waited < 3.0f && !(any && h.answered && s.said >= h.when)) continue;
                back_.erase(back);
                s.cut = false;
            }
            const float at[3] = {s.p.pos[0], s.p.pos[2], s.p.yaw};
            if (any) R.put_at(id, at, s.p.with, s.cut, dt);
        }
    }
    // Whether the one steered here is so no longer, by the host's word: she is going down, or
    // it has given the tiller away. It takes its word that she is theirs a moment to come.
    bool lost(const build::Rafts& R, int me) {
        const build::Raft* r = R.copy() ? R.find(R.aboard()) : nullptr;
        if (!r) { mine_ = false; return false; }
        mine_ = mine_ || r->helm == me;
        return r->sinking || (mine_ && r->helm != me);
    }

private:
    struct Back { bool answered = false; double when = 0.0; float waited = 0.0f; };
    std::unordered_map<uint32_t, Back> back_;
    std::vector<uint32_t> ids_;
    bool mine_ = false;                    // the host has said so
};

}  // namespace server
}  // namespace engine

#endif
