// ---------------------------------------------------------------------------
// POISE (docs/adr-033): how much knocking about a body takes before it
// staggers. One rule for the player and for every creature.
//
// A blow WEARS it. While any is left the blow does its damage and nothing
// else; when it is gone the body staggers, and the poise is whole again. It
// does not trickle back: `back_s` after the last blow it is whole at once, so
// it can be counted. Through a stagger and for `immune_s` after one it cannot
// be worn at all, so no crowd holds anyone helpless.
//
// Session state, like a swing: nothing here is saved.
// ---------------------------------------------------------------------------
#ifndef ENGINE_POISE_H
#define ENGINE_POISE_H

namespace engine {

struct Poise {
    float worn = 0.0f;       // by blows since it was last whole
    float since = 0.0f;      // seconds since the last of them
    float left = 0.0f;       // of the stagger, s
    float whole = 0.0f;      // the stagger's length
    float immune = 0.0f;     // s after it in which it cannot be worn
    float dir[2] = {0, 0};   // the way the blow went, unit, over the ground
    bool  fore = false;      // struck from behind: it goes forward

    bool staggered() const { return left > 0.0f; }
    // 0 as the stagger begins to 1 as it ends.
    float u() const { return whole > 1e-4f ? 1.0f - left / whole : 1.0f; }

    // True if this blow broke it. `max` 0 or less has no poise to break.
    bool blow(float amount, float max, float stagger_s, float immune_s) {
        if (amount <= 0.0f || max <= 0.0f || left > 0.0f || immune > 0.0f) return false;
        worn += amount;
        since = 0.0f;
        if (worn < max - 1e-4f) return false;
        worn = 0.0f;
        left = whole = stagger_s;
        immune = immune_s;
        return true;
    }
    // Which way it was struck, for a body facing (fx, fz).
    void struck(float dx, float dz, float fx, float fz) {
        dir[0] = dx;
        dir[1] = dz;
        fore = dx * fx + dz * fz > 0.0f;
    }
    void update(float dt, float back_s) {
        if (left > 0.0f) {
            left -= dt;
            if (left < 1e-5f) left = 0.0f;
            return;
        }
        if (immune > 0.0f) immune = immune > dt ? immune - dt : 0.0f;
        if (worn > 0.0f && (since += dt) >= back_s - 1e-4f) worn = 0.0f;
    }
};

}  // namespace engine

#endif
