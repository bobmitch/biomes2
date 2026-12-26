// ---------------------------------------------------------------------------
// THROWING what is in the hand (docs/adr-027-throwing.md). Pure arithmetic:
// no physics, no drawing, no input -- main.cpp's throw_frame has those.
//
// HOLD the right button to aim: the strength builds over the item's
// charge_s and stays at full; the wheel sets it by hand from then on. LEFT
// CLICK throws at whatever it has reached; letting the right button go puts
// the arm down with nothing thrown. What an item is worth thrown is its row
// (items.json `throw`, ThrowStats): a bow would be the same aim over a row
// that says no arc is drawn.
// ---------------------------------------------------------------------------
#ifndef ENGINE_PLAYER_THROWING_H
#define ENGINE_PLAYER_THROWING_H

#include "engine/player/items.h"

#include <cmath>

namespace engine {
namespace player {

class ThrowAim {
public:
    void begin() { aiming_ = true; charge_ = 0.0f; by_hand_ = false; }
    void cancel() { aiming_ = false; charge_ = 0.0f; by_hand_ = false; }
    bool aiming() const { return aiming_; }
    float charge() const { return charge_; }      // 0 the weakest throw, 1 the hardest
    void update(float dt, float charge_s) {
        if (!aiming_ || by_hand_ || dt <= 0.0f) return;
        charge_ = clamp01(charge_ + dt / (charge_s > 0.01f ? charge_s : 0.01f));
    }
    // The wheel: a tenth a notch, and the strength no longer builds by itself.
    void nudge(float notches) {
        if (!aiming_) return;
        by_hand_ = true;
        charge_ = clamp01(charge_ + 0.1f * notches);
    }

private:
    static float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
    bool  aiming_ = false, by_hand_ = false;
    float charge_ = 0.0f;
};

inline float throw_speed(const ThrowStats& t, float charge) {
    return t.speed_min + (t.speed_max - t.speed_min) * charge;
}

// The velocity a throw leaves at: along the view `fwd` (unit), raised by
// loft_deg -- all of it looking level, none looking straight up or down.
inline void throw_velocity(const ThrowStats& t, const float fwd[3], float charge, float out[3]) {
    const float flat = std::sqrt(fwd[0] * fwd[0] + fwd[2] * fwd[2]);
    const float v = throw_speed(t, charge);
    if (flat < 1e-4f) {
        out[0] = out[2] = 0.0f;
        out[1] = fwd[1] < 0.0f ? -v : v;
        return;
    }
    const float pitch = std::atan2(fwd[1], flat) + t.loft_deg * 0.01745329252f * flat;
    const float c = std::cos(pitch) * v;
    out[0] = fwd[0] / flat * c;
    out[1] = std::sin(pitch) * v;
    out[2] = fwd[2] / flat * c;
}

// One step of a thrown thing's flight, integrated as the physics world does
// it (velocity first, then position), so the arc drawn is the arc flown.
inline void throw_step(float pos[3], float vel[3], float gravity, float dt) {
    vel[1] -= gravity * dt;
    for (int k = 0; k < 3; ++k) pos[k] += vel[k] * dt;
}

// The same for a thing on its OWN path, no body in the physics world (a spear
// in the air): exact whatever the frame's length.
inline void throw_step_point(float pos[3], float vel[3], float gravity, float dt) {
    pos[0] += vel[0] * dt;
    pos[1] += vel[1] * dt - 0.5f * gravity * dt * dt;
    pos[2] += vel[2] * dt;
    vel[1] -= gravity * dt;
}

// The charge that leaves at `share` of the hardest speed.
inline float charge_for(const ThrowStats& t, float share) {
    const float span = t.speed_max - t.speed_min;
    const float c = span > 1e-4f ? (share * t.speed_max - t.speed_min) / span : 1.0f;
    return c < 0.0f ? 0.0f : (c > 1.0f ? 1.0f : c);
}

// What it does, hitting at `speed`: all of it at the hardest throw, in
// proportion under that, and up to half as much again falling from a height.
inline float throw_damage(const ThrowStats& t, float speed) {
    if (!t.damage_by_speed) return t.damage;
    const float k = speed / t.speed_max;
    return t.damage * (k > 1.5f ? 1.5f : k);
}

// ... and what it wears off that creature's poise, the same way.
inline float throw_poise(const ThrowStats& t, float speed) {
    return t.damage > 0.0f ? t.poise * throw_damage(t, speed) / t.damage : 0.0f;
}

// Where the point of a thing flying point first is: `reach` ahead of its
// middle, along its path.
inline void throw_tip(const float pos[3], const float vel[3], float reach, float out[3]) {
    const float l = std::sqrt(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
    for (int k = 0; k < 3; ++k) out[k] = pos[k] + (l > 1e-5f ? vel[k] / l * reach : 0.0f);
}

}  // namespace player
}  // namespace engine

#endif
