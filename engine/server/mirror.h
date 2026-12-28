// ---------------------------------------------------------------------------
// A PLAYER'S OWN COPY OF THE WORLD (docs/adr-036-multiplayer.md decision 5; phase 3):
// built from the seed like the host's, and past that made of nothing but what it is
// told (feed.h). It does as each event says, in the order they come, runs the clock
// and what goes by the clock between them, and holds what it has against the host's
// marks. Where things are while they move is not put into the world here: `tracks` has
// it, and what is drawn asks that (places.h).
//
// It is not simulated: nothing here falls, spawns, burns a wall or despawns. A tree
// over a dug hole does come down by itself (GameWorld::settle_on_ground), as the
// ground it stands on is the same.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_MIRROR_H
#define ENGINE_SERVER_MIRROR_H

#include "engine/server/places.h"
#include "engine/server/things.h"
#include "engine/svdag/brick_store.h"

#include <functional>
#include <unordered_map>
#include <vector>

namespace engine {
namespace server {

class Mirror {
public:
    // All of it outlives this, and is this one's alone to write.
    void init(const Stores& s) { s_ = s; }
    // An event of the world's: false for one that is something else (Tell::Arrived).
    bool hear(const Event& e);
    // Places have come.
    void hear(const Places& p) { tracks.hear(p); }
    Tracks tracks;
    // A creature as last told of, also once it is gone, until it has been drawn to its
    // end. Null: never heard of, or long gone.
    const CreatureState* creature(uint64_t serial) const;
    // Where this player's own body is now. Their machine moves it, and says so.
    void me(const Place& p) { me_ = p; have_me_ = true; }
    std::function<void(const Places&)> say;
    // Seconds pass here.
    void update(float dt);
    // These are not as the host has them, by its marks: it is to be told.
    std::function<void(What, const std::vector<uint64_t>&)> amiss;

    bool ready() const { return ready_; }     // what is round them is in: they can begin to play
    bool whole() const { return whole_; }     // ... and everything else
    double game_time() const { return game_s_; }
    float  rate() const { return rate_; }

    struct Tally { uint64_t digs = 0, bricks = 0, things = 0, gone = 0, marks = 0, amiss = 0, refused = 0; } tally;

private:
    void brick(const Event& e);
    void marks(const Event& e);
    void set_clock();
    void set_clock(const ClockState& c);

    Stores s_;
    Brick part_;                              // one that is still coming, and which
    uint64_t part_of_ = 0;
    int part_word_ = -1;                      // the next word of it, -1 for none
    double game_s_ = 0.0, play_s_ = 0.0;
    double cooked_to_ = 0.0;                  // the clock, as far as what cooks has been run on by it
    float rate_ = 0.0f;
    bool ready_ = false, whole_ = false;
    std::unordered_map<uint64_t, CreatureState> creatures_;
    Place me_;
    bool have_me_ = false;
    Saying saying_;
    float since_me_ = 0.0f;
    double here_ = 0.0;
};

}  // namespace server
}  // namespace engine

#endif
