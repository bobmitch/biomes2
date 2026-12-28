// ---------------------------------------------------------------------------
// THE QUEUE between players and the host (docs/adr-036-multiplayer.md decision 2 and
// phase 3), while both are in one program. Alone, a request goes through memory as
// it is and is answered before `ask` returns: the player's frame lies between two
// steps, which is when the host serves anyway, so nothing is gained by making them
// wait for the next.
//
// `rough` is the DEBUG SWITCH (the game's --net-rough <ms> <loss %>): every message
// is encoded, takes half the ping each way give or take a fifth (so some overtake
// others), and that share of them is lost, and as many again arrive twice. What is
// lost is made good here: a request is sent again until it is answered, an event
// until it is acknowledged. A socket replaces the two pipes and nothing else.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_LINK_H
#define ENGINE_SERVER_LINK_H

#include "engine/server/host.h"

#include <functional>
#include <map>
#include <vector>

namespace engine {
namespace server {

class Link {
public:
    using Then = std::function<void(const Answer&)>;

    void init(Host& host) { host_ = &host; }
    // `ping_s` there and back; `loss` 0..1. Both 0: through memory.
    void rough(float ping_s, float loss);
    bool direct() const { return ping_ <= 0.0f && loss_ <= 0.0f; }
    float ping() const { return ping_; }
    float loss() const { return loss_; }

    // `then` is told what came of it, once: at once if direct, from update()
    // otherwise. False, and `then` told it was refused, if too many wait already
    // or it is no proper request.
    bool ask(int player, Request q, Then then);
    // The host has something to tell a player.
    void tell(int player, Event e);
    std::function<void(int player, const Event&)> on_event;

    // Seconds pass: what has arrived is served, then answered.
    void update(float dt);
    // ... as many as it takes for everything asked to be answered. False if a
    // minute was not enough.
    bool settle();
    // Drop everything on its way, for a world that is being replaced: each `then`
    // is told it was refused.
    void clear();
    void forget(int player);

    // What a player is still waiting to hear about, oldest first.
    void waiting(int player, const std::function<void(const Request&)>& f) const;
    bool waiting(int player, Ask a, uint64_t target) const;
    size_t waiting() const;

    struct Tally { uint64_t sent = 0, lost = 0, twice = 0, bad = 0, asked = 0, bytes = 0; } tally;

private:
    struct Wait { Request q; Then then; float since = 0.0f; };   // since it was last sent
    struct Untold { Event e; float since = 0.0f; };
    struct End {                           // one player's
        uint32_t next = 1;                 // their next request
        std::map<uint32_t, Wait> waits;
        uint32_t heard = 0;                // the last event they have acted on
        uint32_t told = 0;                 // the last the host has sent
        std::vector<Untold> untold;        // ... and not had acknowledged
    };
    struct Parcel { float at = 0.0f; int player = 0; bool up = false; std::vector<uint8_t> bytes; };
    void send(int player, bool up, const Message& m);
    void arrived(const Parcel& p);
    void answered(int player, const Answer& a);
    float roll();

    Host* host_ = nullptr;
    float ping_ = 0.0f, loss_ = 0.0f, now_ = 0.0f;
    uint64_t dice_ = 0x9E3779B97F4A7C15ull;
    std::map<int, End> ends_;
    std::vector<Parcel> road_;
};

}  // namespace server
}  // namespace engine

#endif
