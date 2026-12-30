// ---------------------------------------------------------------------------
// WHO IS IN BED, and when the night passes for everybody (docs/adr-036-multiplayer.md
// decision 9): with HALF of those in the world in bed. Every machine then darkens its own
// sleepers' screens, and when they are dark the world's clock goes to morning. The host's to
// count (host.h), and told to all of them whenever it changes. Somebody who is on his own
// has no use for it: his game stops while he sleeps.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_NIGHT_H
#define ENGINE_SERVER_NIGHT_H

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>

namespace engine {
namespace build { class PieceTable; class Structures; struct Placed; }
namespace player { class ItemTable; }
namespace progress { class WorldClock; }
namespace server {
class Simulation;

// --- the rules a bed goes by, the same for whoever keeps the world -----------------------

// What a piece still wants to be under cover, or "" when it is.
std::string cover_wants(Simulation& sim, const build::PieceTable& pieces, const build::Placed& q);
// Why nobody can sleep in `bed` now, or "" when they can: the hour, a roof and walls, a fire, an enemy.
std::string sleep_refusal(Simulation& sim, const build::Structures& builds, const progress::WorldClock& clock, const player::ItemTable& items, uint32_t bed);
// The game second they wake, and whether that is past already.
double wakes_at(const progress::WorldClock& clock, const player::ItemTable& items);
bool   morning(const progress::WorldClock& clock, const player::ItemTable& items);
// The clock goes there. Seconds of PLAY that were: the weather sleeps through them too.
double night_goes(progress::WorldClock& clock, const player::ItemTable& items);

const float kNightFalls = 1.2f;            // seconds a sleeper's screen takes to darken

class Night {
public:
    void lie(int player, uint32_t bed) { beds_[player] = bed; }
    // Up again. Once the night is passing it passes, whoever changes his mind.
    void rise(int player) { beds_.erase(player); }
    void clear() { beds_.clear(); left_ = -1.0f; }

    int  abed() const { return int(beds_.size()); }
    bool lies(int player) const { return beds_.count(player) != 0; }
    int  in(uint32_t bed) const { for (const auto& b : beds_) if (b.second == bed) return b.first; return 0; }
    static int wanted(int people) { return people < 1 ? 1 : (people + 1) / 2; }
    bool passing() const { return left_ >= 0.0f; }

    // Seconds go by, with so many `people` up and about or in bed. True once a night: now
    // the clock is to go to morning, and everybody is up. `over`: it is morning anyway.
    bool update(float dt, int people, bool over) {
        if (passing()) {
            if ((left_ -= dt) > 0.0f) return false;
            clear();
            return true;
        }
        if (over) beds_.clear();
        if (abed() > 0 && abed() >= wanted(people)) left_ = kNightFalls;
        return false;
    }

private:
    std::map<int, uint32_t> beds_;         // whose, by player
    float left_ = -1.0f;                   // until the clock goes, under 0 it is not to
};

}  // namespace server
}  // namespace engine

#endif
