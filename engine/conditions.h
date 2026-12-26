// ---------------------------------------------------------------------------
// CONDITIONS (docs/adr-034): what a body has for a while after a blow. One rule
// for the player and for every creature.
//
// Each has a METER, as poise has. A blow builds it (`builds`, on a tool or an
// attack), it drains when left alone, and full it gives the condition, which
// takes health by the second until its time is out. Full again while it runs,
// it starts over; it never doubles. What a body needs before it gives in is its
// own number, and 0 is a body that never does.
//
// Session state, like poise: nothing here is saved.
// ---------------------------------------------------------------------------
#ifndef ENGINE_CONDITIONS_H
#define ENGINE_CONDITIONS_H

#include "worldgen/assign/json_lite.h"

#include <stdexcept>
#include <string>

namespace engine {

enum Condition { kBleeding, kBurning, kConditions };
// As the data and the scripts name them.
inline const char* condition_name(int c) { return c == kBleeding ? "bleed" : c == kBurning ? "burn" : ""; }

struct ConditionTuning {
    struct Row {
        float time_s, damage_s, health_s;   // how long; health a second, and the share of the whole on top
    } row[kConditions] = {{8.0f, 1.0f, 0.005f}, {4.0f, 2.5f, 0.01f}};
    float drain_s = 2.0f;                         // the meters, a second
    float player[kConditions] = {30.0f, 20.0f};   // what the player's body gives in at
    float bleed_run = 2.0f;        // bleeding does this many times as much at a run
    float bleed_still = 3.0f;      // ... and stops this many times as fast standing still
    float burn_rain = 3.0f;        // full rain on a burning body, the same
    float burn_roll_s = 2.0f;      // a dodge takes this off it
    float burn_garment_s = 2.0f;   // points a second, off everything worn
    float hearth_s = 40.0f, hearth_m = 0.45f;   // standing in a fire: built a second, within this of its middle
};

struct Afflictions {
    float meter[kConditions] = {0, 0};
    float left[kConditions] = {0, 0};        // seconds of it, 0 not at all
    bool  players[kConditions] = {false, false};   // the player's doing: whose kill it is

    bool on(int c) const { return left[c] > 0.0f; }
    bool any() const { return on(kBleeding) || on(kBurning) || meter[0] > 0.0f || meter[1] > 0.0f; }

    // True if this began it. `at`: what the body gives in at.
    bool build(int c, float amount, float at, bool by_player, const ConditionTuning& t) {
        if (amount <= 0.0f || at <= 0.0f) return false;
        meter[c] += amount;
        if (meter[c] < at - 1e-3f) return false;
        meter[c] = 0.0f;
        const bool fresh = !on(c);
        left[c] = t.row[c].time_s;
        players[c] = by_player;
        return fresh;
    }
    // A frame: the health condition c takes, its time run on `faster` times as fast.
    float run(int c, float dt, float max_health, float faster, const ConditionTuning& t) {
        meter[c] = meter[c] > t.drain_s * dt ? meter[c] - t.drain_s * dt : 0.0f;
        if (!on(c)) return 0.0f;
        const float real = left[c] < dt * faster ? left[c] / faster : dt;
        left[c] -= dt * faster;
        if (left[c] < 1e-5f) left[c] = 0.0f;
        return real * (t.row[c].damage_s + t.row[c].health_s * max_health);
    }
};

// {"bleed": 12, "burn": 20}; only those named are set, a typo is refused.
inline void parse_condition_row(const jsonlite::Value& v, const std::string& who, float out[kConditions]) {
    for (const auto& kv : v.obj) {
        if (!kv.first.empty() && kv.first[0] == '_') continue;
        int c = 0;
        while (c < kConditions && kv.first != condition_name(c)) ++c;
        if (c == kConditions) throw std::runtime_error(who + ": '" + kv.first + "' is not bleed or burn");
        out[c] = float(v.number(kv.first));
        if (out[c] < 0.0f) throw std::runtime_error(who + ": " + kv.first + " >= 0");
    }
}

}  // namespace engine

#endif
