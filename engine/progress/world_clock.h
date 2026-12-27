// ---------------------------------------------------------------------------
// The WORLD'S clock (docs/adr-036-multiplayer.md phase 1): game seconds since
// day 1 at 00:00. There is one, however many players are in the world, and it is
// saved with the world (saves.h). It lived in Survival, which advanced it as a
// character ate and tired, so two characters would have run two days at once. A
// character only reads it, to date its journal.
// ---------------------------------------------------------------------------
#ifndef ENGINE_PROGRESS_WORLD_CLOCK_H
#define ENGINE_PROGRESS_WORLD_CLOCK_H

#include <cmath>

namespace engine {
namespace progress {

class WorldClock {
public:
    // Seconds of play a day takes (items.json's `clock` block).
    void   set_day_length(float play_s) { if (play_s > 0.0f) day_play_s_ = play_s; }
    // Game seconds a second of play is worth.
    float  rate() const { return float(kDay / double(day_play_s_)); }

    double seconds() const { return s_; }
    int    day() const { return int(s_ / kDay) + 1; }                         // 1, 2, ...
    float  hour() const { return float(std::fmod(s_, kDay) / 3600.0); }       // 0..24

    void   set(double game_s) { s_ = game_s < 0.0 ? 0.0 : game_s; }
    void   advance(double game_s) { set(s_ + game_s); }
    // A frame of play. 0 while paused.
    void   run(float play_s) { if (play_s > 0.0f) s_ += double(play_s) * double(rate()); }

private:
    static constexpr double kDay = 86400.0;
    double s_ = 14.0 * 3600.0;
    float  day_play_s_ = 1800.0f;
};

}  // namespace progress
}  // namespace engine

#endif
