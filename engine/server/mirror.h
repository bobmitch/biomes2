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

#include <deque>
#include <functional>
#include <map>
#include <memory>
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
    // ONE THAT MOVES AS IT WAS at a moment of the host's clock, for that long too: what
    // is drawn is the past, and what a thing is belongs to the same moment as where it
    // is. Of a moment before it was first heard of, as it was then.
    const Event* as_of(What w, uint64_t key, double when) const;
    // When the body that creature left bursts, on that clock. False: not said yet.
    bool bursts(uint64_t serial, double& when) const;
    // Where this player's own body is now. Their machine moves it, and says so.
    void me(const Place& p) { me_ = p; have_me_ = true; }
    std::function<void(const Places&)> say;
    // THEIR OWN DIG IS SEEN AT ONCE (decision 5), before the host has said so: it is
    // done here on a guess, and every word of the host's about the ground is done to the
    // ground without it, and the guess laid over that again. So what stands in the end is
    // the host's, in the host's order, whatever was guessed. Say what came of asking
    // (`answered`) by the number this gives: refused, the ground is as it was.
    uint32_t guess_dig(const float at[3], float radius, bool fill, uint8_t material);
    void answered(uint32_t guess, bool dug);
    size_t guesses() const { return guesses_.size(); }
    // Seconds pass here.
    void update(float dt);
    // These are not as the host has them, by its marks: it is to be told.
    std::function<void(What, const std::vector<uint64_t>&)> amiss;

    bool ready() const { return ready_; }     // what is round them is in: they can begin to play
    bool whole() const { return whole_; }     // ... and everything else
    double game_time() const { return game_s_; }
    double play_time() const { return play_s_; }          // what the weather and the waves run on
    float  rate() const { return rate_; }

    struct Tally { uint64_t digs = 0, bricks = 0, things = 0, gone = 0, marks = 0, amiss = 0, refused = 0, guessed = 0, guessed_right = 0; } tally;

private:
    void brick(const Event& e);
    void marks(const Event& e);
    void set_clock();
    void set_clock(const ClockState& c);
    struct Guess {
        uint32_t id = 0;
        DigState dig;
        std::vector<std::pair<BrickKey, std::shared_ptr<Brick> > > under;   // as they were: null, there was none
        float since = -1.0f;                                  // seconds since the host said it was done
    };
    void lay(Guess& g);
    void lift();
    void settle(const std::function<void()>& word);           // `word` done to the ground as the host has it

    Stores s_;
    Brick part_;                              // one that is still coming, and which
    uint64_t part_of_ = 0;
    int part_word_ = -1;                      // the next word of it, -1 for none
    double game_s_ = 0.0, play_s_ = 0.0;
    double ahead_[2] = {0.0, 0.0};            // how much of each of those is to be lost again
    double cooked_to_ = 0.0;                  // the clock, as far as what cooks has been run on by it
    float rate_ = 0.0f;
    bool ready_ = false, whole_ = false;
    struct Kept { std::deque<Event> was; bool gone = false; };
    std::unordered_map<uint64_t, Kept> kept_[3];              // by Place::Of
    std::map<uint64_t, double> bursts_;
    std::deque<Guess> guesses_;
    uint32_t next_guess_ = 1;
    Place me_;
    bool have_me_ = false;
    Saying saying_;
    float since_me_ = 0.0f;
    double here_ = 0.0;
};

}  // namespace server
}  // namespace engine

#endif
