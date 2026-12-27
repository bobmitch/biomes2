// ---------------------------------------------------------------------------
// THE GUARD (docs/adr-037): a weapon held up in the way. While it is up a blow
// from in front does less, wears less poise and costs stamina; raised in the
// last instant before the blow it is a PARRY, which takes nothing and throws
// the attacker off balance instead.
//
// Pure timing: main.cpp says when a body can hold one, and what a blow meets.
// The numbers are items.json's player.guard and a tool's own `guard`.
//
// A parry is the PRESS'S: only a guard raised within kPressKept of the button
// going down can be one, so it is never had by a guard that comes back up by
// itself after a swing. And a guard let down and put straight up again gives
// none for again_s, so the button cannot be drummed.
// ---------------------------------------------------------------------------
#ifndef ENGINE_PLAYER_GUARD_H
#define ENGINE_PLAYER_GUARD_H

#include <cmath>

namespace engine {
namespace player {

struct Guard {
    static constexpr float kPressKept = 0.25f;   // s
    bool  held = false;      // the button is down
    bool  up = false;
    bool  fresh = false;     // this raising can parry
    float t = 0.0f;          // seconds up
    float down = 1e3f;       // seconds since it was last up
    float asked = 1e3f;      // ... since the press
    float knock = 1e3f;      // ... since it last met a blow, for how it looks

    void press() { held = true; asked = 0.0f; }
    void release() { held = false; }
    void lower() {
        if (!up) return;
        up = fresh = false;
        down = 0.0f;
    }
    // `can`: whatever else the body is at allows it. True as it goes up.
    bool update(float dt, bool can, float again_s) {
        asked += dt;
        knock += dt;
        if (up) t += dt;
        else down += dt;
        if (!held || !can) { lower(); return false; }
        if (up) return false;
        up = true;
        t = 0.0f;
        fresh = asked <= kPressKept && down >= again_s;
        return true;
    }
    bool parries(float parry_s) const { return up && fresh && t <= parry_s + 1e-4f; }
    // Is a blow from (dx, dz) away in front of a body facing `yaw`?
    static bool covers(float yaw, float dx, float dz, float arc_deg) {
        const float l = std::sqrt(dx * dx + dz * dz);
        if (l < 1e-4f) return true;
        return (dx * std::sin(yaw) + dz * std::cos(yaw)) / l >= std::cos(arc_deg * 0.5f * 0.01745329252f);
    }
};

}  // namespace player
}  // namespace engine

#endif
