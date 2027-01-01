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
// lost is made good here: a request is sent again until it is answered, events
// until they are acknowledged. A SOCKET REPLACES THE TWO PIPES and nothing else
// (`wire`, docs/adr-036 phase 4): the same bytes go by it, as messages that may be
// lost, and what has to arrive is made good here as it always was. One link has both
// kinds at once: the host's own player goes through memory, his friends by wire.
//
// EVENTS ARE ACTED ON IN THE ORDER THEY WERE TOLD, each once: what has overtaken
// another waits for it. They travel as many to a message as fit.
//
// A SAVE CUTS BOTH WAYS AT ONCE (Tell::Save, decision 8). It is told of when every request
// the host had done by then has been answered, and no answer to a later one is acted on
// before: so what the player has at that moment, with what is still unanswered given back
// (`waiting`), is what goes with the world as the host saved it. An answer that is too
// early is dropped, and asked for again as a lost one is.
//
// PLACES ARE THE OTHER KIND (decision 7): the newest is all that counts, so they are
// sent once and never again, and one that comes after a newer has is thrown away.
// They share the road with the rest and nothing else: neither waits for the other.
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
    // THIS PLAYER IS AT THE OTHER END OF A WIRE. `up`: this is their own machine, and
    // what goes out are their requests; else the host's, and it is what they are told.
    // `send` takes one message; `ping` says how long one is there and back, seconds.
    void wire(int player, bool up, std::function<void(const std::vector<uint8_t>&)> send, std::function<float()> ping);
    bool wired(int player) const;
    // ... and one has come off it. False: it was no message, or none for this end.
    bool came(int player, const uint8_t* bytes, size_t n);
    float ping() const { return ping_; }
    float loss() const { return loss_; }

    // `then` is told what came of it, once: at once if direct, from update()
    // otherwise. False, and `then` told it was refused, if too many wait already
    // or it is no proper request.
    bool ask(int player, Request q, Then then);
    // The host has something to tell a player: at once, or with whatever else there
    // is by the next flush.
    void tell(int player, const Event& e) { post(player, e); flush(player); }
    void post(int player, const Event& e);
    void flush(int player);
    std::function<void(int player, const Event&)> on_event;
    // Bytes of events a player has been sent and not said they have had.
    size_t backlog(int player) const;
    // Seconds the oldest of them has been waited for: somebody who never says so is not playing.
    float overdue(int player) const;
    // Messages of theirs it had no time to read, less what goes by: many, and they mean it harm.
    float over(int player) const { const auto e = ends_.find(player); return e == ends_.end() ? 0.0f : e->second.over; }
    // What a player has of these is not what the host's marks say (mirror.h). Not
    // made good if it is lost: the next round of marks finds it again.
    void amiss(int player, What what, const std::vector<uint64_t>& keys);
    std::function<void(int player, What, uint64_t key)> on_amiss;

    // Where things are just now: `up` a player's own body, else what the host has for
    // them. All of it is of one moment, however many messages it takes; at once if direct.
    void cast(int player, bool up, const Places& p);
    std::function<void(int player, bool up, const Places&)> on_places;

    // Seconds pass: what has arrived is served, then answered.
    void update(float dt);
    // ... as many as it takes for everything asked to be answered. False if a
    // minute was not enough. What is on a wire goes by nobody's clock and is not
    // waited for (`idle`, if set, is called to take what comes off it, for a second
    // and a half at most).
    bool settle();
    std::function<void()> idle;
    // Drop everything on its way, for a world that is being replaced: each `then`
    // is told it was refused.
    void clear();
    void forget(int player);
    // A test's: true, and this answer was lost on its way.
    std::function<bool(const Answer&)> lose;

    // What a player is still waiting to hear about, oldest first.
    void waiting(int player, const std::function<void(const Request&)>& f) const;
    bool waiting(int player, Ask a, uint64_t target) const;
    // They have heard of a save, and its moment has not come yet.
    bool saving(int player) const { const auto e = ends_.find(player); return e != ends_.end() && e->second.saving; }
    size_t waiting() const;

    // `down`: what the host sent, kWrap a message included; `places` as much of that as
    // was places, and `stale` how many came after a newer.
    struct Tally { uint64_t sent = 0, lost = 0, twice = 0, bad = 0, asked = 0, bytes = 0, down = 0, events = 0, again = 0, places = 0, stale = 0, unread = 0; } tally;
    // From another machine: so many messages at once, and as many again each second; of places
    // fewer. What is over is not read.
    static constexpr float kWords = 600.0f, kCasts = 200.0f;
    static const size_t kWrap = 28 + 20;     // IP and UDP, and about what a sockets library adds

private:
    struct Wait { Request q; Then then; float since = 0.0f; int times = 0; };   // since it was last sent, and how often again
    struct Untold { std::vector<uint8_t> bytes; uint32_t last = 0; float since = 0.0f, age = 0.0f; int times = 0; };
    struct End {                           // one player's
        uint32_t next = 1;                 // their next request
        std::map<uint32_t, Wait> waits;
        uint32_t heard = 0;                // the last event they have acted on
        std::map<uint32_t, std::vector<Event> > ahead;   // come before their turn, by their first
        bool acks = false;                 // something came: say so
        uint32_t told = 0;                 // the last the host has sent
        std::vector<Event> post;           // ... and what it has yet to
        std::map<uint32_t, Untold> untold; // messages not acknowledged, by their first
        uint32_t saves = 0;                // the last of them that was a save
        bool saving = false;               // one has been heard of, and waits for the answers up to
        Event save;                        // ... its `upto`
        uint32_t cast[2] = {0, 0}, caught[2] = {0, 0};   // the last places sent and heard, down and up
        std::function<void(const std::vector<uint8_t>&)> wire;   // set: they are at the other end of it
        std::function<float()> wire_ping;
        bool up = false;                                 // ... or this is their end
        float words = kWords, casts = kCasts;            // messages of theirs that are still listened to
        float over = 0.0f;
    };
    struct Parcel { float at = 0.0f; int player = 0; bool up = false; std::vector<uint8_t> bytes; };
    void send(int player, bool up, const Message& m);
    void carry(int player, bool up, const std::vector<uint8_t>& bytes);
    void hear(int player, Message& m);
    void catch_places(int player, bool up, const Places& p);
    bool arrived(const Parcel& p);
    bool direct(int player) const { return direct() && !wired(player); }
    void answered(int player, const Answer& a);
    void saved(int player);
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
