#include "engine/props/drops.h"
#include "engine/props/drop_mesh.h"
#include "engine/physics/physics_world.h"
#include "engine/player/throwing.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace engine {

namespace {

float srgb_to_linear(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

const double kDay = 86400.0;

// A small integer hash to a float in [0, 1): the lumps on a haunch and a
// fleece, and a thrown drop's bearing.
float hash01(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
    return float(x & 0xFFFFFFu) / 16777216.0f;
}

// The shortest distance between segments p0-p1 and q0-q1 (Ericson 5.1.9).
float seg_seg(const float p0[3], const float p1[3], const float q0[3], const float q1[3]) {
    float d1[3], d2[3], r[3];
    for (int k = 0; k < 3; ++k) { d1[k] = p1[k] - p0[k]; d2[k] = q1[k] - q0[k]; r[k] = p0[k] - q0[k]; }
    auto dot = [](const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    const float a = dot(d1, d1), e = dot(d2, d2), f = dot(d2, r);
    float s = 0.0f, t = 0.0f;
    if (a <= 1e-9f && e <= 1e-9f) {
    } else if (a <= 1e-9f) {
        t = std::min(std::max(f / e, 0.0f), 1.0f);
    } else {
        const float c = dot(d1, r);
        if (e <= 1e-9f) {
            s = std::min(std::max(-c / a, 0.0f), 1.0f);
        } else {
            const float b = dot(d1, d2), den = a * e - b * b;
            s = den > 1e-9f ? std::min(std::max((b * f - c * e) / den, 0.0f), 1.0f) : 0.0f;
            t = (b * s + f) / e;
            if (t < 0.0f) { t = 0.0f; s = std::min(std::max(-c / a, 0.0f), 1.0f); }
            else if (t > 1.0f) { t = 1.0f; s = std::min(std::max((b - c) / a, 0.0f), 1.0f); }
        }
    }
    float dd = 0.0f;
    for (int k = 0; k < 3; ++k) {
        const float x = (p0[k] + d1[k] * s) - (q0[k] + d2[k] * t);
        dd += x * x;
    }
    return std::sqrt(dd);
}

void qrot(const float q[4], const float v[3], float out[3]) {
    const float t[3] = {2.0f * (q[1] * v[2] - q[2] * v[1]), 2.0f * (q[2] * v[0] - q[0] * v[2]),
                        2.0f * (q[0] * v[1] - q[1] * v[0])};
    out[0] = v[0] + q[3] * t[0] + (q[1] * t[2] - q[2] * t[1]);
    out[1] = v[1] + q[3] * t[1] + (q[2] * t[0] - q[0] * t[2]);
    out[2] = v[2] + q[3] * t[2] + (q[0] * t[1] - q[1] * t[0]);
}

}  // namespace

void Drops::init() {
    drop_mesh();   // now, not on the first throw
    ready_ = true;
}

void Drops::set_shape(const std::string& item, Shape shape, bool lasts) {
    for (ShapeOf& t : shapes_)
        if (t.item == item) { t.shape = shape; t.lasts = lasts; return; }
    shapes_.push_back(ShapeOf{item, shape, lasts});
}

bool Drops::lasts(const std::string& item) const {
    for (const ShapeOf& t : shapes_) if (t.item == item) return t.lasts;
    return false;
}

Drops::Shape Drops::shape_of(const std::string& item) const {
    for (const ShapeOf& t : shapes_)
        if (t.item == item) return t.shape;
    return Shape::Bundle;
}

float Drops::scale_of(Shape s) const {
    switch (s) {
        case Shape::GibMeat: case Shape::GibBone: case Shape::GibFleece: case Shape::GibPebble: return 0.12f;
        case Shape::Branch: return kBranchLength;
        case Shape::Haunch: return kHaunchSize;
        case Shape::Fleece: return kFleeceSize;
        case Shape::Lump: return kLumpSize;
        case Shape::Pouch: return kPouchSize;
        case Shape::Grave: return kGraveScale;
        case Shape::Held: return 1.0f;
        default: return tune_.size;
    }
}

// About its middle: what the aim ray and the touch catch measure against.
float Drops::radius_of(Shape s) const {
    switch (s) {
        case Shape::Branch: return 0.35f;
        case Shape::Haunch: return 0.2f + kHaunchSize * 0.3f;
        case Shape::Fleece: return 0.2f + kFleeceSize * 0.3f;
        case Shape::Lump: return 0.2f + kLumpSize * 0.3f;
        case Shape::Pouch: return 0.2f + kPouchSize * 0.3f;
        case Shape::Grave: return 0.6f * kGraveScale;
        case Shape::Held: return 0.45f;
        default: return pick_radius();
    }
}

void Drops::centre_of(const Drop& d, float c[3]) const {
    const float sc = scale_for(d);
    const float m[3] = {drop_mesh().mid[int(d.shape)][0] * sc, drop_mesh().mid[int(d.shape)][1] * sc, drop_mesh().mid[int(d.shape)][2] * sc};
    float r[3];
    qrot(d.rot, m, r);
    for (int k = 0; k < 3; ++k) c[k] = d.pos[k] + r[k];
}

// Its collider: a STATIC capsule along the heap's own length. Static, not
// dynamic -- a bundle of firewood lying in a wood is scenery, and a drop
// that can be shoved is a drop that wakes up, drifts and needs a body for
// ever (the trap gaps.md records against the felled pieces).
void Drops::add_body(Drop& d) {
    if (physics_ && !d.body && d.shape == Shape::Grave) {
        // The headstone: an upright capsule as wide as the stone. Not the
        // mound, which is a hand's height of earth and is walked over.
        const float yaw = 2.0f * std::atan2(d.rot[1], d.rot[3]);
        const float cs = std::cos(yaw), sn = std::sin(yaw);
        const float k = kGraveScale;
        const float bz = -0.03f * k, r = 0.1f * k, half = 0.18f * k;
        // Model +x turned by the yaw: (cos, -sin) in x and z -- the same
        // rotation qrot applies about y.
        const float ax = cs, az = -sn, fx = sn * bz, fz = cs * bz;
        const float a[3] = {d.pos[0] + fx - ax * half, d.pos[1] + 0.45f * k, d.pos[2] + fz - az * half};
        const float b[3] = {d.pos[0] + fx + ax * half, d.pos[1] + 0.45f * k, d.pos[2] + fz + az * half};
        d.body = physics_->add_static_capsule(a, b, r + 0.02f);
        return;
    }
    if (!physics_ || d.body || d.shape != Shape::Bundle) return;
    const float yaw = 2.0f * std::atan2(d.rot[1], d.rot[3]);
    const float cs = std::cos(yaw), sn = std::sin(yaw);
    const float half = tune_.size * 0.3f, up = tune_.size * kBodyRadius;
    const float a[3] = {d.pos[0] - cs * half, d.pos[1] + up, d.pos[2] - sn * half};
    const float b[3] = {d.pos[0] + cs * half, d.pos[1] + up, d.pos[2] + sn * half};
    d.body = physics_->add_static_capsule(a, b, tune_.size * kBodyRadius);
}

uint32_t Drops::add(const std::string& item, int count, const float pos[3], double game_s, Shape shape) {
    if (count <= 0 || item.empty()) return 0;
    // A bundle asked for is the item's OWN shape: a spit taken down sets
    // its meat down as a joint, not as a heap of logs. A branch is only
    // ever asked for by name.
    if (shape == Shape::Bundle) shape = shape_of(item);
    // Merge first: a wall of forty panels coming down must not leave forty
    // bodies, and two bundles of the same wood a hand's width apart are one
    // pile to anybody looking at them.
    const float m2 = tune_.merge_m * tune_.merge_m;
    for (Drop& d : d_) {
        if (shape != Shape::Bundle) break;   // a branch is one stick, never a pile
        if (d.going || d.pulled || d.tossed || d.wear > 0.0f || d.item != item || d.shape != Shape::Bundle || d.count > kMostInPile - count) continue;
        const float dx = d.pos[0] - pos[0], dy = d.pos[1] - pos[1], dz = d.pos[2] - pos[2];
        if (dx * dx + dy * dy + dz * dz > m2) continue;
        d.count += count;
        d.spawn_s = game_s;        // a pile kept topped up does not rot from the bottom
        d.pop = (std::min)(d.pop, 0.55f);   // ...and swells a little as it grows
        return d.id;
    }
    Drop d;
    d.id = next_id_++;
    d.item = item;
    d.count = count;
    d.shape = shape;
    // The despawn clock starts NOW. Left at 0, every drop set down past
    // despawn_days of game time was born already expired and faded out
    // within a second (--survival-test B5).
    d.spawn_s = game_s;
    for (int k = 0; k < 3; ++k) d.pos[k] = pos[k];
    // SET DOWN ON THE GROUND, not dropped onto it. There is no falling
    // phase at all: a dynamic body would have to tumble, settle, be
    // levelled and then be swapped for this anyway, and every step of that
    // was a way for a heap of logs to come to rest standing on its ends.
    if (ground_) d.pos[1] = ground_(d.pos[0], d.pos[2], d.pos[1] + 1.0f);
    // A yaw of its own, from its id, so a row of them is not a row.
    const uint32_t h = d.id * 2654435761u;
    const float yaw = float(h & 0xFFFFu) / 65535.0f * 6.2831853f;
    d.rot[0] = 0.0f;
    d.rot[1] = std::sin(yaw * 0.5f);
    d.rot[2] = 0.0f;
    d.rot[3] = std::cos(yaw * 0.5f);
    add_body(d);
    if (shape == Shape::Bundle) d.pop = 0.0f;
    d_.push_back(d);
    return d.id;
}

uint32_t Drops::add_grave(const std::string& owner, const std::vector<player::Carried>& contents,
                          const float pos[3], double game_s) {
    Drop d;
    d.id = next_id_++;
    d.shape = Shape::Grave;
    d.owner = owner;
    d.contents = contents;
    for (const auto& c : contents) d.count += c.count;
    d.spawn_s = game_s;
    d.own_tint = true;
    d.tint[0] = srgb_to_linear(0.46f);
    d.tint[1] = srgb_to_linear(0.46f);
    d.tint[2] = srgb_to_linear(0.44f);
    for (int k = 0; k < 3; ++k) d.pos[k] = pos[k];
    if (ground_) d.pos[1] = ground_(d.pos[0], d.pos[2], d.pos[1] + 1.0f);
    const uint32_t h = d.id * 2654435761u;
    const float yaw = float(h & 0xFFFFu) / 65535.0f * 6.2831853f;
    d.rot[1] = std::sin(yaw * 0.5f);
    d.rot[3] = std::cos(yaw * 0.5f);
    add_body(d);
    d_.push_back(d);
    return d.id;
}

std::vector<player::Carried> Drops::grave_contents(uint32_t id) const {
    for (const Drop& d : d_)
        if (d.id == id && d.shape == Shape::Grave) return d.contents;
    return std::vector<player::Carried>();
}

void Drops::set_grave_contents(uint32_t id, const std::vector<player::Carried>& contents) {
    for (size_t i = 0; i < d_.size(); ++i) {
        Drop& d = d_[i];
        if (d.id != id || d.shape != Shape::Grave) continue;
        d.contents.clear();
        d.count = 0;
        for (const auto& c : contents)
            if (c.count > 0) { d.contents.push_back(c); d.count += c.count; }
        if (d.contents.empty()) {
            if (d.body && physics_) physics_->remove_body(d.body);
            d_[i] = d_.back();
            d_.pop_back();
        }
        return;
    }
}

size_t Drops::graves() const {
    size_t n = 0;
    for (const Drop& d : d_) if (d.shape == Shape::Grave) ++n;
    return n;
}

void Drops::set_held_body(const std::string& item, const std::vector<PhysicsWorld::HullPart>& hulls, float mass,
                          float kg_m3, float reach, float friction, float bounce) {
    HeldBody& h = held_[item];
    h.hulls = hulls;
    h.friction = friction;
    h.bounce = bounce;
    h.mass = mass;
    h.kg_m3 = kg_m3;
    h.reach = reach;
    if (physics_) h.sweep = physics_->keep_sweep_shape(hulls, h.sweep);
}

float Drops::held_sweep(const std::string& item, const float from[3], const float rot[4], const float dir[3],
                        float len) {
    const auto h = held_.find(item);
    if (h == held_.end() || !physics_) return -1.0f;
    // The items are read before there is a physics world: made when first asked for.
    if (h->second.sweep < 0) h->second.sweep = physics_->keep_sweep_shape(h->second.hulls, -1);
    return physics_->shape_sweep(h->second.sweep, from, rot, dir, len);
}

float Drops::held_reach(const std::string& item) const {
    const auto h = held_.find(item);
    return h == held_.end() ? 0.0f : h->second.reach;
}

void Drops::note_look(uint32_t id, bool held) {
    for (Drop& d : d_) if (d.id == id) d.unheld = held ? 0 : d.unheld + 1;
}

namespace {
// The turn that points the mesh's +Y along `v`.
void rot_along(const float v[3], float q[4]) {
    const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l < 1e-5f) return;
    const float w = 1.0f + v[1] / l;
    if (w < 1e-4f) { q[0] = 1.0f; q[1] = q[2] = q[3] = 0.0f; return; }   // straight down
    q[0] = v[2] / l; q[1] = 0.0f; q[2] = -v[0] / l; q[3] = w;             // (0,1,0) x v, 1 + v.y
    const float n = std::sqrt(q[0] * q[0] + q[2] * q[2] + q[3] * q[3]);
    for (int k = 0; k < 4; ++k) q[k] /= n;
}
}  // namespace

uint32_t Drops::throw_point(const std::string& item, const float hand[3], const float pos[3], const float vel[3],
                            double game_s) {
    if (!physics_ || held_.find(item) == held_.end()) return 0;
    Drop d;
    d.id = next_id_++;
    d.item = item;
    d.count = 1;
    d.shape = Shape::Held;
    d.spawn_s = game_s;
    d.flying = d.point = true;
    d.stays_s = held_[item].stays;
    for (int k = 0; k < 3; ++k) {
        d.pos[k] = d.prev[k] = pos[k];
        d.tip[k] = d.tip0[k] = hand[k];
        d.fly_v[k] = vel[k];
    }
    rot_along(vel, d.rot);
    d_.push_back(d);
    return d.id;
}

void Drops::come_loose(Drop& d, const float vel[3], const float spin[3]) {
    d.point = d.stuck = false;
    d.flying = true;
    d.air_t = d.still_t = d.free_t = 0.0f;   // it falls: the throw is over
    add_flying_body(d, vel, spin);
    if (!d.body) d.flying = false;
}

// A frame of a thing flying point first: exactly along its path, its point
// swept for what it meets. It STICKS in it, but skids off a surface it meets
// at under twelve degrees; the sea takes its way off it.
void Drops::fly_point(Drop& d, float dt) {
    const float reach = held_reach(d.item);
    d.air_t += dt;
    player::throw_step_point(d.pos, d.fly_v, PhysicsWorld::kGravity, dt);
    rot_along(d.fly_v, d.rot);
    for (int k = 0; k < 3; ++k) d.tip0[k] = d.tip[k];
    player::throw_tip(d.pos, d.fly_v, reach, d.tip);
    d.swept = true;
    const float sp = std::sqrt(d.fly_v[0] * d.fly_v[0] + d.fly_v[1] * d.fly_v[1] + d.fly_v[2] * d.fly_v[2]);
    if (sp < 1e-3f) return;
    const float dir[3] = {d.fly_v[0] / sp, d.fly_v[1] / sp, d.fly_v[2] / sp};
    float n[3];
    const float t = physics_->point_ray(d.tip0, d.tip, n);
    if (t >= 0.0f) {
        float s[3] = {d.tip[0] - d.tip0[0], d.tip[1] - d.tip0[1], d.tip[2] - d.tip0[2]};
        const float l = std::sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
        for (int k = 0; k < 3; ++k) d.tip[k] = d.tip0[k] + s[k] / l * t;
        const float into = -(n[0] * dir[0] + n[1] * dir[1] + n[2] * dir[2]);
        const bool has_n = n[0] != 0.0f || n[1] != 0.0f || n[2] != 0.0f;
        if (has_n && into < 0.2f && d.stays_s <= 0.0f) {
            float v[3];
            const float spin[3] = {dir[2] * 3.0f, 0.0f, -dir[0] * 3.0f};
            for (int k = 0; k < 3; ++k) {
                v[k] = 0.45f * (d.fly_v[k] + 1.6f * into * sp * n[k]);
                d.pos[k] = d.tip[k] - dir[k] * reach + n[k] * 0.08f;
            }
            come_loose(d, v, spin);
            return;
        }
        for (int k = 0; k < 3; ++k) d.pos[k] = d.tip[k] + dir[k] * (0.12f - reach);
        d.flying = d.point = false;
        d.stuck = true;
        d.still_t = 0.0f;
        return;
    }
    const SeaParams& sea = physics_->sea();
    if (sea.on && d.tip0[1] >= sea.level && d.tip[1] < sea.level) {
        const float v[3] = {d.fly_v[0] * 0.3f, d.fly_v[1] * 0.3f, d.fly_v[2] * 0.3f}, spin[3] = {0, 0, 0};
        come_loose(d, v, spin);
        return;
    }
    // Out past the ground physics holds: it comes down where it was going.
    if (d.air_t > 6.0f) {
        d.flying = d.point = false;
        if (ground_) d.pos[1] = ground_(d.pos[0], d.pos[2], d.pos[1] + 200.0f);
    }
}

uint32_t Drops::toss(const std::string& item, int count, float wear, const float pos[3], const float vel[3], int by, double game_s) {
    if (count <= 0 || item.empty()) return 0;
    const float yaw = hash01(next_id_ * 5u) * 6.2831853f, s = 0.70710678f;
    uint32_t id = 0;
    if (count == 1 && lasts(item) && held_.find(item) != held_.end()) {
        // On its side, its haft any way round.
        const float rot[4] = {s * std::cos(yaw), 0.0f, s * std::sin(yaw), s}, spin[3] = {0.0f, 1.5f, 0.0f};
        id = throw_held(item, pos, rot, vel, spin, false, game_s);
    }
    if (!id) {
        const float spin[3] = {2.0f * std::cos(yaw), 0.0f, 2.0f * std::sin(yaw)};
        id = throw_out(item, count, pos, vel, spin, game_s);
    }
    for (Drop& d : d_) {
        if (d.id != id) continue;
        d.wear = wear;
        d.struck = true;
        d.tossed = by != 0;
        if (d.tossed) d.thrower = by;
    }
    return id;
}

uint32_t Drops::throw_held(const std::string& item, const float pos[3], const float rot[4], const float vel[3],
                           const float spin[3], bool lit, double game_s) {
    Drop d;
    d.id = next_id_;
    d.item = item;
    d.count = 1;
    d.shape = Shape::Held;
    d.spawn_s = game_s;
    d.flying = true;
    d.lit = lit;
    for (int k = 0; k < 3; ++k) d.pos[k] = d.prev[k] = pos[k];
    for (int k = 0; k < 4; ++k) d.rot[k] = rot[k];
    add_flying_body(d, vel, spin);
    if (!d.body) return 0;
    for (int k = 0; k < 3; ++k) d.fly_v[k] = vel[k];
    // No drag until it touches something: the arc shown is the arc flown.
    physics_->set_body_damping(d.body, 0.0f, 0.0f);
    ++next_id_;
    d_.push_back(d);
    return d.id;
}

void Drops::spend_blow(uint32_t id) {
    for (Drop& d : d_) {
        if (d.id != id) continue;
        d.struck = true;
        if (physics_ && (d.point || d.stuck)) {   // a spear: it drops from where it struck
            const float v[3] = {-0.05f * d.fly_v[0], 0.5f, -0.05f * d.fly_v[2]}, spin[3] = {0, 0, 0};
            for (int k = 0; k < 3; ++k) d.pos[k] = d.prev[k];
            come_loose(d, v, spin);
            return;
        }
        if (!d.body || !physics_) return;
        float lin[3] = {0, 0, 0}, ang[3] = {0, 0, 0};
        physics_->body_velocity(d.body, lin, ang);
        const float back[3] = {-0.18f * lin[0], 1.5f, -0.18f * lin[2]};
        physics_->set_body_velocity(d.body, back, ang);
        return;
    }
}

void Drops::wake_held(uint32_t id) {
    for (Drop& d : d_) {
        if (d.id != id || d.shape != Shape::Held || d.flying || d.going) continue;
        const float zero[3] = {0, 0, 0};
        for (int k = 0; k < 3; ++k) d.prev[k] = d.pos[k];
        d.moved = false;
        if (d.stuck) {             // drawn out of what it was in
            const float back[3] = {0.0f, -0.25f, 0.0f};
            float b[3];
            qrot(d.rot, back, b);
            for (int k = 0; k < 3; ++k) d.pos[k] += b[k];
        }
        d.unheld = 0;
        come_loose(d, zero, zero);
        return;
    }
}

float Drops::path_distance(const float a0[3], const float a1[3], const float b0[3], const float b1[3]) {
    return seg_seg(a0, a1, b0, b1);
}

void Drops::add_flying_body(Drop& d, const float vel[3], const float spin[3]) {
    if (!physics_ || d.body) return;
    if (d.shape == Shape::Held) {
        const auto h = held_.find(d.item);
        if (h == held_.end() || h->second.hulls.empty()) return;
        d.body = physics_->add_compound(h->second.hulls, d.pos, d.rot, h->second.mass, vel, spin, h->second.friction,
                                        h->second.bounce);
        if (!d.body) return;
        physics_->watch_contacts(d.body, true);
        physics_->set_float_density(d.body, h->second.kg_m3);
        return;
    }
    const std::vector<float>& h = drop_mesh().hull[int(d.shape)];
    const float sc = scale_for(d);
    std::vector<float> pts(h.size());
    for (size_t i = 0; i < h.size(); ++i) pts[i] = h[i] * sc;
    // Nominal masses (ADR-018 decision 2): they matter only to how far a
    // blast throws one.
    float mass = 6.0f;
    if (d.shape == Shape::Haunch) mass = 1.2f;
    else if (d.shape == Shape::Fleece) mass = 0.6f;
    else if (d.shape == Shape::Branch) mass = 0.4f;
    else if (d.shape == Shape::Lump) mass = 4.0f;
    else if (d.shape == Shape::Pouch) mass = 2.0f;
    if (d.gib) mass = 520.0f * sc * sc * sc;   // flesh: a sphere of it, near enough
    if (d.shape == Shape::GibPebble) mass = 1100.0f * sc * sc * sc;   // rock, a flattened lump of it
    d.body = physics_->add_convex(pts.data(), unsigned(pts.size() / 3), d.pos, d.rot, mass, vel, spin);
    if (d.body) {
        physics_->watch_contacts(d.body, true);
        // What it is MADE of, for the sea (ADR-026 phase 0): the mass above
        // is nominal, so the body's own mass over its hull says nothing.
        const int s = int(d.shape);
        if (s >= 0 && s < player::DropTuning::kFloats) physics_->set_float_density(d.body, tune_.float_kg_m3[s]);
    }
}

uint32_t Drops::throw_out(const std::string& item, int count, const float pos[3], const float vel[3],
                          const float spin[3], double game_s) {
    if (count <= 0 || item.empty()) return 0;
    if (!physics_) return add(item, count, pos, game_s, shape_of(item));
    Drop d;
    d.id = next_id_++;
    d.item = item;
    d.count = count;
    d.shape = shape_of(item);
    d.spawn_s = game_s;
    d.flying = true;
    for (int k = 0; k < 3; ++k) d.pos[k] = d.prev[k] = pos[k];
    // A random orientation of its own, so a handful thrown together do not
    // leave in step: a unit quaternion from the id (Shoemake).
    const float u1 = hash01(d.id * 3u + 1u), u2 = hash01(d.id * 3u + 2u), u3 = hash01(d.id * 3u + 3u);
    const float a = std::sqrt(1.0f - u1), b = std::sqrt(u1);
    d.rot[0] = a * std::sin(6.2831853f * u2);
    d.rot[1] = a * std::cos(6.2831853f * u2);
    d.rot[2] = b * std::sin(6.2831853f * u3);
    d.rot[3] = b * std::cos(6.2831853f * u3);
    add_flying_body(d, vel, spin);
    if (!d.body) {                   // physics would not take it: set it down
        d.flying = false;
        if (ground_) d.pos[1] = ground_(d.pos[0], d.pos[2], d.pos[1] + 1.0f);
        d.rot[0] = d.rot[2] = 0.0f;
        const float l = std::sqrt(d.rot[1] * d.rot[1] + d.rot[3] * d.rot[3]);
        d.rot[1] /= l; d.rot[3] /= l;
        add_body(d);
    }
    d_.push_back(d);
    return d.id;
}

uint32_t Drops::throw_gib(int kind, float size, const float srgb[3], const float pos[3], const float vel[3],
                          const float spin[3], float life_s, float rest_life, float max_travel) {
    if (!physics_ || size <= 0.0f) return 0;
    // Past the cap the OLDEST goes, fading out where it lies.
    size_t live = 0;
    uint32_t oldest = 0;
    for (const Drop& d : d_)
        if (d.gib && !d.going) {
            ++live;
            if (!oldest || d.id < oldest) oldest = d.id;
        }
    if (live >= size_t(max_gibs_))
        for (Drop& d : d_)
            if (d.id == oldest) d.going = true;
    Drop d;
    d.id = next_id_++;
    d.gib = true;
    d.count = 1;
    d.shape = kind == 1 ? Shape::GibBone : (kind == 2 ? Shape::GibFleece : (kind == 3 ? Shape::GibPebble : Shape::GibMeat));
    d.rest_life = rest_life;
    d.max_travel = max_travel;
    for (int k = 0; k < 3; ++k) d.origin[k] = pos[k];
    d.size = size;
    d.own_tint = true;
    for (int k = 0; k < 3; ++k) d.tint[k] = srgb_to_linear(srgb[k]);
    d.life = life_s;
    d.flying = true;
    for (int k = 0; k < 3; ++k) d.pos[k] = d.prev[k] = pos[k];
    const float u1 = hash01(d.id * 3u + 1u), u2 = hash01(d.id * 3u + 2u), u3 = hash01(d.id * 3u + 3u);
    const float a = std::sqrt(1.0f - u1), b = std::sqrt(u1);
    d.rot[0] = a * std::sin(6.2831853f * u2);
    d.rot[1] = a * std::cos(6.2831853f * u2);
    d.rot[2] = b * std::sin(6.2831853f * u3);
    d.rot[3] = b * std::cos(6.2831853f * u3);
    add_flying_body(d, vel, spin);
    if (!d.body) return 0;
    d_.push_back(d);
    return d.id;
}

size_t Drops::pebbles() const {
    size_t n = 0;
    for (const Drop& d : d_) if (d.gib && d.shape == Shape::GibPebble && !d.going) ++n;
    return n;
}

size_t Drops::gibs() const {
    size_t n = 0;
    for (const Drop& d : d_) if (d.gib && !d.going) ++n;
    return n;
}

int Drops::shove(const float c[3], float radius, float speed, float lift) {
    if (!physics_ || radius <= 0.0f) return 0;
    int n = 0;
    for (Drop& d : d_) {
        if (d.flying || d.going || d.pulled || d.shape == Shape::Grave || d.shape == Shape::Held) continue;
        float dir[3] = {d.pos[0] - c[0], d.pos[1] - c[1], d.pos[2] - c[2]};
        const float dist = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        if (dist > radius) continue;
        const float fall = 1.0f - dist / radius;
        if (dist > 1e-4f) for (float& x : dir) x /= dist; else { dir[0] = 0.0f; dir[1] = 1.0f; dir[2] = 0.0f; }
        const float vel[3] = {dir[0] * speed * fall, dir[1] * speed * fall + lift * fall, dir[2] * speed * fall};
        const float spin[3] = {(hash01(d.id * 7u) - 0.5f) * 12.0f, (hash01(d.id * 7u + 1u) - 0.5f) * 6.0f,
                               (hash01(d.id * 7u + 2u) - 0.5f) * 12.0f};
        if (d.body) { physics_->remove_body(d.body); d.body = 0; }
        // Lifted a hair, so a drop lying ON the ground does not start inside it.
        d.pos[1] += 0.05f;
        for (int k = 0; k < 3; ++k) d.prev[k] = d.pos[k];
        d.flying = true;
        d.moved = false;
        d.air_t = 0.0f;
        d.still_t = 0.0f;
        d.free_t = 1e9f;
        add_flying_body(d, vel, spin);
        if (!d.body) { d.flying = false; d.pos[1] -= 0.05f; add_body(d); continue; }
        ++n;
    }
    return n;
}

size_t Drops::flying() const {
    size_t n = 0;
    for (const Drop& d : d_) if (d.flying) ++n;
    return n;
}

// A flying drop has come to rest: it becomes the drop it always was -- a
// pose, a count, a static collider if it is a bundle -- and MERGES into a
// resting drop of the same item nearby, so a hunt leaves piles and not a
// scatter of bodies (ADR-018 decision 1). May remove d_[i].
void Drops::settle(size_t i) {
    Drop& d = d_[i];
    if (d.body && physics_) physics_->remove_body(d.body);
    d.body = 0;
    d.flying = false;
    // Fell through an edit seam, or out of the world: back onto the ground.
    if (ground_) {
        const float g = ground_(d.pos[0], d.pos[2], d.pos[1] + 2.0f);
        if (d.pos[1] < g - 0.3f) d.pos[1] = g;
    }
    if (d.gib || d.shape == Shape::Held) return;   // a gib, or a thing thrown, lies where it lands, alone
    if (d.shape != Shape::Branch) {
        const float m2 = tune_.merge_m * tune_.merge_m;
        for (size_t j = 0; j < d_.size(); ++j) {
            if (j == i) continue;
            Drop& o = d_[j];
            if (o.going || o.flying || o.pulled || o.gib || o.item != d.item || o.shape != d.shape || o.count > kMostInPile - d.count) continue;
            if (o.tossed != d.tossed || o.wear > 0.0f || d.wear > 0.0f) continue;   // how worn each is would be lost
            const float dx = o.pos[0] - d.pos[0], dy = o.pos[1] - d.pos[1], dz = o.pos[2] - d.pos[2];
            if (dx * dx + dy * dy + dz * dz > m2) continue;
            o.count += d.count;
            if (d.spawn_s > o.spawn_s) o.spawn_s = d.spawn_s;
            d_[i] = d_.back();
            d_.pop_back();
            return;
        }
    }
    add_body(d);
}

void Drops::catches(const float a[3], const float b[3], float radius, std::vector<Catch>& out) const {
    for (const Drop& d : d_) {
        if (!d.flying || d.going || d.gib || d.tossed || d.shape == Shape::Held || d.air_t < tune_.catch_grace_s || d.free_t < kAirborneGap) continue;
        float c[3], pc[3];
        centre_of(d, c);
        // Swept: last frame's middle to this frame's. A joint of meat at
        // 6 m/s moves ten centimetres a frame, a third of the capsule.
        const float off[3] = {c[0] - d.pos[0], c[1] - d.pos[1], c[2] - d.pos[2]};
        for (int k = 0; k < 3; ++k) pc[k] = d.prev[k] + off[k];
        const float r = radius + 0.5f * scale_of(d.shape) * (d.shape == Shape::Branch ? 0.2f : 0.6f);
        if (seg_seg(pc, c, a, b) > r) continue;
        Catch k;
        k.id = d.id;
        k.item = d.item;
        k.count = d.count;
        out.push_back(k);
    }
}

void Drops::cues(const float from[3], float reach, size_t max, std::vector<Cue>& out) const {
    out.clear();
    const float r2 = reach * reach;
    for (const Drop& d : d_) {
        if (!reachable(d) || d.flying || d.lit) continue;   // a burning torch needs no glint
        float c[3];
        centre_of(d, c);
        const float dx = c[0] - from[0], dy = c[1] - from[1], dz = c[2] - from[2];
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > r2) continue;
        Cue q;
        q.id = d.id;
        for (int k = 0; k < 3; ++k) q.pos[k] = c[k];
        q.radius = 0.5f * scale_for(d) * (d.shape == Shape::Branch ? 0.5f : 0.6f);
        q.d2 = d2;
        out.push_back(q);
    }
    if (out.size() > max) {
        std::partial_sort(out.begin(), out.begin() + std::ptrdiff_t(max), out.end(),
                          [](const Cue& a, const Cue& b) { return a.d2 < b.d2; });
        out.resize(max);
    }
}

float Drops::extent_of(const Drop& d) const {
    // The touch catch's own figure for a heap (0.6 of its half size); a
    // branch is a stick, so its HALF LENGTH -- a hand reaching its end is a
    // hand on it.
    return 0.5f * scale_for(d) * (d.shape == Shape::Branch ? 0.8f : 0.6f);
}

void Drops::within(const float a[3], const float b[3], float body_r, float reach, std::vector<Catch>& out) const {
    for (const Drop& d : d_) {
        if (!reachable(d) || d.tossed || d.shape == Shape::Held) continue;   // what they threw is taken with E
        // Still in the air: only once it has left whatever threw it, as
        // the touch catch waits (a kill's loot is not swept out of the
        // body that is throwing it).
        if (d.flying && d.air_t < tune_.catch_grace_s) continue;
        float c[3];
        centre_of(d, c);
        if (seg_seg(c, c, a, b) - body_r - extent_of(d) > reach) continue;
        Catch k;
        k.id = d.id;
        k.item = d.item;
        k.count = d.count;
        out.push_back(k);
    }
}

void Drops::set_middle(Drop& d, const float c[3]) const {
    float m[3];
    centre_of(d, m);
    for (int k = 0; k < 3; ++k) d.pos[k] += c[k] - m[k];
}

uint32_t Drops::pull(uint32_t id, int want, const float target[3], PullBy by, int player) {
    size_t i = 0;
    while (i < d_.size() && d_[i].id != id) ++i;
    if (i == d_.size() || !reachable(d_[i])) return 0;
    if (want > 0 && want < d_[i].count) {
        // Part of a pile: that much of it goes, and the pile stays a pile.
        Drop part = d_[i];
        part.id = next_id_++;
        part.count = want;
        part.body = 0;
        d_[i].count -= want;
        d_.push_back(part);
        i = d_.size() - 1;
    }
    Drop& d = d_[i];
    if (d.body && physics_) physics_->remove_body(d.body);
    d.body = 0;
    d.flying = d.point = d.stuck = d.swept = d.grounded = d.moved = false;
    d.pulled = true;
    d.puller = player;
    d.by = by;
    d.pull_t = 0.0f;
    d.offered_s = -1.0f;
    centre_of(d, d.pull_from);
    float s = 0.0f;
    for (int k = 0; k < 3; ++k) s += (target[k] - d.pull_from[k]) * (target[k] - d.pull_from[k]);
    d.pull_s = (std::min)(tune_.pull_max_s, tune_.pull_s + tune_.pull_s_per_m * std::sqrt(s));
    return d.id;
}

void Drops::pulls(float dt, const std::vector<Target>& targets, std::vector<Arrival>& out) {
    out.clear();
    for (size_t i = 0; i < d_.size(); ++i) {
        Drop& d = d_[i];
        if (!d.pulled) continue;
        const float* target = nullptr;
        for (const Target& t : targets)
            if (t.player == d.puller) target = t.at;
        if (!target) { let_fall(d.id); continue; }
        float s = 0.0f;
        for (int k = 0; k < 3; ++k) s += (target[k] - d.pull_from[k]) * (target[k] - d.pull_from[k]);
        if (s > kPullLost * kPullLost) { let_fall(d.id); continue; }
        d.pull_t += dt;
        const float u = (std::min)(1.0f, d.pull_t / d.pull_s);
        const float e = u * u;                                    // from rest, faster all the way
        float c[3];
        for (int k = 0; k < 3; ++k) c[k] = d.pull_from[k] + (target[k] - d.pull_from[k]) * e;
        c[1] += tune_.pull_lift_m * 4.0f * u * (1.0f - u);        // up off the ground, and in
        for (int k = 0; k < 3; ++k) d.prev[k] = d.pos[k];
        set_middle(d, c);
        // Smaller over the last of it, or a heap of logs swallows the body.
        d.shrink = 1.0f - (1.0f - tune_.pull_shrink) * e;
        if (u < 1.0f) continue;
        if (d.offered_s >= 0.0f) {                                // still with them, until they say
            if ((d.offered_s += dt) > kOfferS) let_fall(d.id);
            continue;
        }
        d.offered_s = 0.0f;
        Arrival a;
        a.player = d.puller;
        a.id = d.id;
        a.item = d.item;
        a.count = d.count;
        a.by = d.by;
        a.held = d.shape == Shape::Held;
        a.wear = d.wear;
        out.push_back(a);
    }
}

void Drops::let_fall(uint32_t id, const float* target, float body_r) {
    for (Drop& d : d_) {
        if (d.id != id || !d.pulled) continue;
        d.pulled = false;
        float vel[3] = {0, 0, 0};
        const float spin[3] = {(hash01(d.id * 7u) - 0.5f) * 5.0f, 0.0f, (hash01(d.id * 7u + 2u) - 0.5f) * 5.0f};
        if (target) {
            // It is INSIDE the player: put down beside them, back the way it
            // came, or the first way round from there with nothing in it.
            const float out = body_r + extent_of(d) + 0.1f;
            float bx = d.pull_from[0] - target[0], bz = d.pull_from[2] - target[2];
            const float l = std::sqrt(bx * bx + bz * bz);
            if (l > 1e-3f) { bx /= l; bz /= l; } else { bx = 1.0f; bz = 0.0f; }
            float c[3] = {target[0], target[1], target[2]};
            for (int k = 0; k < 8; ++k) {
                static const float cs[8] = {1.0f, 0.7071f, 0.7071f, 0.0f, 0.0f, -0.7071f, -0.7071f, -1.0f};
                static const float sn[8] = {0.0f, 0.7071f, -0.7071f, 1.0f, -1.0f, 0.7071f, -0.7071f, 0.0f};
                const float x = bx * cs[k] - bz * sn[k], z = bx * sn[k] + bz * cs[k];
                const float dir[3] = {x, 0.0f, z};
                if (physics_ && physics_->static_sweep(target, dir, out, 0.15f) >= 0.0f) continue;
                c[0] = target[0] + x * out;
                c[2] = target[2] + z * out;
                vel[0] = x * 0.8f;
                vel[1] = 0.6f;
                vel[2] = z * 0.8f;
                break;
            }
            set_middle(d, c);
        }
        for (int k = 0; k < 3; ++k) d.prev[k] = d.pos[k];
        d.moved = false;
        come_loose(d, vel, spin);
        if (!d.body) {                   // no physics: set down, as throw_out does
            if (ground_) d.pos[1] = ground_(d.pos[0], d.pos[2], d.pos[1] + 1.0f);
            add_body(d);
        }
        return;
    }
}

void Drops::let_all_fall(int player) {
    for (size_t i = 0; i < d_.size(); ++i)
        if (d_[i].pulled && d_[i].puller == player) let_fall(d_[i].id);
}
void Drops::set_thrower(uint32_t id, int player) {
    for (Drop& d : d_)
        if (d.id == id) d.thrower = player;
}

size_t Drops::pulling() const {
    size_t n = 0;
    for (const Drop& d : d_) if (d.pulled) ++n;
    return n;
}

void Drops::drawn(const Drop& d, float pos[3], float rot[4]) const {
    for (int k = 0; k < 3; ++k) pos[k] = d.pos[k];
    for (int k = 0; k < 4; ++k) rot[k] = d.rot[k];
    const float u = physics_ ? physics_->between() : 1.0f;
    if (!d.moved || u >= 1.0f) return;
    float dot = 0.0f, l2 = 0.0f;
    for (int k = 0; k < 4; ++k) dot += d.rot[k] * d.prev_rot[k];
    const float s = dot < 0.0f ? -1.0f : 1.0f;
    for (int k = 0; k < 3; ++k) pos[k] = d.prev[k] + (d.pos[k] - d.prev[k]) * u;
    for (int k = 0; k < 4; ++k) { rot[k] = s * d.prev_rot[k] * (1.0f - u) + d.rot[k] * u; l2 += rot[k] * rot[k]; }
    for (int k = 0; k < 4; ++k) rot[k] /= std::sqrt(l2);
}

void Drops::update(float dt, double game_s) {
    for (Drop& d : d_) {
        d.moved = d.flying && physics_ && (d.point || d.body);
        if (d.moved) for (int k = 0; k < 4; ++k) d.prev_rot[k] = d.rot[k];
        d.pop = (std::min)(1.0f, d.pop + dt / kPopS);
        if (!d.pulled) d.shrink = (std::min)(1.0f, d.shrink + dt / 0.15f);   // let fall: its own size again
    }
    // Thrown drops first: pose from physics, then whether they are in the
    // air, still, or done flying.
    if (physics_) {
        const std::vector<PhysicsWorld::Touch>& touch = physics_->touches();
        for (size_t i = 0; i < d_.size();) {
            Drop& d = d_[i];
            if (told_ && lasting(d)) { ++i; continue; }
            d.swept = false;
            if (d.stuck) d.still_t += dt;      // how long it has been in there
            if (d.flying && d.point) {
                for (int k = 0; k < 3; ++k) d.prev[k] = d.pos[k];
                if (dt > 0.0f) fly_point(d, dt);
                ++i;
                continue;
            }
            if (!d.flying || !d.body) { ++i; continue; }
            for (int k = 0; k < 3; ++k) d.prev[k] = d.pos[k];
            bool active = true;
            physics_->body_pose(d.body, d.pos, d.rot, active);
            d.air_t += dt;
            bool touched = false;
            for (const PhysicsWorld::Touch& t : touch)
                if (t.body == d.body) { touched = true; break; }
            d.grounded = physics_->on_ground(d.body);
            if (d.shape == Shape::Held) touched = touched || physics_->in_contact(d.body);
            // Its velocity as well: physics reports a contact as it BEGINS and
            // leaves out a speculative one, so a fast glancing bounce was
            // never reported and the thing flew on "untouched" to its second.
            // Nothing but gravity acts on it in the air, so any other change
            // is a knock (or the water).
            if (!touched && d.shape == Shape::Held && untouched(d)) {
                float v[3] = {0, 0, 0}, w[3] = {0, 0, 0};
                physics_->body_velocity(d.body, v, w);
                touched = std::fabs(v[0] - d.fly_v[0]) > 0.25f || std::fabs(v[2] - d.fly_v[2]) > 0.25f ||
                          v[1] > d.fly_v[1] + 0.25f;
                for (int k = 0; k < 3; ++k) d.fly_v[k] = v[k];
            }
            // Lying or sliding in the grass a stick is dragged at, which stops
            // it rolling; in the air, before a bounce or after it, it is not.
            if (d.shape == Shape::Held)
                physics_->set_body_damping(d.body, d.grounded ? 0.35f : 0.0f, d.grounded ? 2.2f : 0.0f);
            d.free_t = touched ? 0.0f : d.free_t + dt;
            float lin[3] = {0, 0, 0}, ang[3] = {0, 0, 0};
            physics_->body_velocity(d.body, lin, ang);
            const float sp = std::sqrt(lin[0] * lin[0] + lin[1] * lin[1] + lin[2] * lin[2]);
            d.still_t = sp < tune_.settle_speed ? d.still_t + dt : 0.0f;
            // AFLOAT (ADR-026 phase 0): in the water and lighter than it, so
            // the sea is what holds it up. It keeps its body for as long as
            // that lasts -- settling it would freeze it, static, on a surface
            // that moves. Asleep or not: Jolt sleeps a floating body between
            // waves (physics wakes it when its water moves), and a sleeping
            // body costs nothing. One that SANK (meat, stone) is in the water
            // and not afloat, and settles on the bed as on land. Not "in the
            // water and touching nothing": Jolt reports a contact only as it
            // begins, so a stone lying on the bed touches nothing after the
            // first frame and never settled.
            if (physics_->afloat(d.body)) {
                d.still_t = 0.0f;
                d.air_t = (std::min)(d.air_t, tune_.catch_grace_s + 0.5f);
                ++i;
                continue;
            }
            // SINKING through it: meat goes down at half a metre a second,
            // so air_max_s would freeze it half way to the bed. It settles
            // once it is ON the bed -- asleep, or still and within half a
            // metre of the edited ground under it -- and not before.
            if (physics_->in_water(d.body)) {
                d.air_t = (std::min)(d.air_t, tune_.catch_grace_s + 0.5f);
                const bool on_bed = !ground_ || d.pos[1] < ground_(d.pos[0], d.pos[2], d.pos[1] + 0.5f) + 0.5f;
                if (active && !(on_bed && d.still_t >= tune_.settle_s)) { ++i; continue; }
            }
            if (!active || d.still_t >= tune_.settle_s || d.air_t >= tune_.air_max_s) {
                settle(i);          // may swap the last drop into i
                continue;
            }
            ++i;
        }
    }
    // A gib's life is seconds, not game days: it is a moment.
    for (Drop& d : d_)
        if (d.gib && !d.going) {
            const bool pebble = d.shape == Shape::GibPebble;
            d.age += dt;
            // A pebble: a moment after it stops, or once it has gone too far.
            if (!d.flying && d.rest_life >= 0.0f) {
                d.rest_t += dt;
                if (d.rest_t >= d.rest_life) {
                    d.going = true;
                    if (pebble) ++pebble_ends_.rested;
                    continue;
                }
            }
            if (d.max_travel > 0.0f) {
                const float dx = d.pos[0] - d.origin[0], dy = d.pos[1] - d.origin[1], dz = d.pos[2] - d.origin[2];
                if (dx * dx + dy * dy + dz * dz > d.max_travel * d.max_travel) {
                    d.going = true;
                    if (pebble) ++pebble_ends_.too_far;
                    continue;
                }
            }
            if (d.age >= d.life) {
                d.going = true;
                if (pebble) ++pebble_ends_.aged;
            }
        }
    const double gone_at = double(tune_.despawn_days) * kDay;
    size_t spent = 0;
    Drop* oldest = nullptr;
    for (Drop& d : d_) {
        if (d.stays_s <= 0.0f || d.going || d.point) continue;
        d.stood_s += dt;
        if (d.stood_s > d.stays_s) { d.going = true; continue; }
        ++spent;
        if (!oldest || d.stood_s > oldest->stood_s) oldest = &d;
    }
    if (spent > kMaxSpent) oldest->going = true;
    // Nothing else moves and nothing ticks: a drop is a pose, a count and a
    // static collider. All this does is notice the ones whose time is up.
    for (size_t i = 0; i < d_.size();) {
        Drop& d = d_[i];
        if (told_ && lasting(d)) { ++i; continue; }
        if (!d.going && !d.pulled && !d.gib && d.shape != Shape::Grave && d.shape != Shape::Held && game_s - d.spawn_s > gone_at && !lasts(d.item)) {
            if (keep_ && keep_(d.pos)) d.spawn_s = game_s;
            else d.going = true;
        }
        if (d.going) {
            d.fade -= dt / (tune_.fade_s > 0.0f ? tune_.fade_s : 1.0f);
            if (d.fade <= 0.0f) {
                if (d.body && physics_) physics_->remove_body(d.body);
                d_[i] = d_.back();
                d_.pop_back();
                continue;
            }
        }
        ++i;
    }
}

void Drops::clear() {
    if (physics_)
        for (Drop& d : d_)
            if (d.body) physics_->remove_body(d.body);
    d_.clear();
    next_id_ = told_ ? kOwn : 1;
}

bool Drops::aim(const float eye[3], const float dir[3], const float hand[3], float reach,
                float occluder, Pick& out) const {
    // THE REACH IS FROM THE HAND; THE RAY IS NOT CAPPED BY IT. In third
    // person the camera sits four metres behind the player, so a bundle a
    // metre from their hand is five metres along the ray -- capping the ray
    // at `reach` rejected every one of them, and the whole thing only
    // worked in first person. That read as "the player model is blocking
    // the raycast" and it is Forage::aim's shape that is right: gate on the
    // distance from the HAND, and on the terrain the ray met, never on how
    // far along the ray the thing is.
    bool found = false;
    float best = 1e30f;
    for (const Drop& d : d_) {
        if (d.going || d.gib || d.pulled || d.stays_s > 0.0f) continue;
        // Its middle: the pose is on the ground and the heap is about a
        // quarter of its own length tall; a branch lies flat, a stick long.
        const bool br = d.shape == Shape::Branch;
        // A flying one gets a third more: the crosshair is chasing it.
        const float r = radius_of(d.shape) * (d.flying ? 1.33f : 1.0f);
        float c[3];
        centre_of(d, c);
        const float hx = c[0] - hand[0], hy = c[1] - hand[1], hz = c[2] - hand[2];
        if (hx * hx + hy * hy + hz * hz > reach * reach) continue;
        const float ex = c[0] - eye[0], ey = c[1] - eye[1], ez = c[2] - eye[2];
        const float t = ex * dir[0] + ey * dir[1] + ez * dir[2];
        // A little past the ground the ray met: the bundle sits ON it.
        if (t <= 0.0f || (occluder > 0.0f && t > occluder + 0.5f)) continue;
        const float px = ex - dir[0] * t, py = ey - dir[1] * t, pz = ez - dir[2] * t;
        const float perp2 = px * px + py * py + pz * pz;
        if (perp2 > r * r) continue;
        // Nearest to the CROSSHAIR, not merely nearest along the ray, so
        // the one being looked at wins over one closer to the shoulder.
        const float score = t + 3.0f * std::sqrt(perp2);
        if (score >= best) continue;
        best = score;
        out.id = d.id;
        out.item = d.item;
        out.count = d.count;
        out.dist = t;
        out.branch = br;
        out.grave = d.shape == Shape::Grave;
        out.held = d.shape == Shape::Held;
        out.owner = d.owner;
        found = true;
    }
    return found;
}

int Drops::take(uint32_t id, int want) {
    for (size_t i = 0; i < d_.size(); ++i) {
        Drop& d = d_[i];
        if (d.id != id || d.going || d.shape == Shape::Grave) continue;
        const int give = want <= 0 || want >= d.count ? d.count : want;
        d.count -= give;
        if (d.count <= 0) {
            if (d.body && physics_) physics_->remove_body(d.body);
            d_[i] = d_.back();
            d_.pop_back();
        }
        return give;
    }
    return 0;
}

void Drops::remove(uint32_t id) {
    for (size_t i = 0; i < d_.size(); ++i) {
        if (d_[i].id != id) continue;
        if (d_[i].body && physics_) physics_->remove_body(d_[i].body);
        d_[i] = d_.back();
        d_.pop_back();
        return;
    }
}

void Drops::put(const Drop& from) {
    remove(from.id);
    Drop d = from;
    d.body = 0;
    for (int k = 0; k < 3; ++k) d.prev[k] = d.pos[k];
    if (d.shape == Shape::Grave) {
        d.own_tint = true;
        d.tint[0] = d.tint[1] = srgb_to_linear(0.46f);
        d.tint[2] = srgb_to_linear(0.44f);
    }
    if (!d.flying && !d.pulled) add_body(d);
    next_id_ = (std::max)(next_id_, d.id + 1);
    d_.push_back(d);
}

bool Drops::save(const char* path, uint64_t field_id, std::string& error) const {
    FILE* f = std::fopen(path, "wb");
    if (!f) { error = std::string("cannot write ") + path; return false; }
    // 002: a shape byte; 003: a flags byte (1: still flying, ADR-018);
    // 004: a grave's owner and contents after its flags; 005: how worn a held
    // thing is, and each thing in a grave.
    const char magic[8] = {'D', 'R', 'O', 'P', 'S', '0', '0', '5'};
    std::fwrite(magic, 1, 8, f);
    std::fwrite(&field_id, 8, 1, f);
    uint32_t n = 0;
    for (const Drop& d : d_) if (!d.going && !d.gib && d.stays_s <= 0.0f) ++n;
    std::fwrite(&n, 4, 1, f);
    for (const Drop& d : d_) {
        if (d.going || d.gib || d.stays_s > 0.0f) continue;
        const uint32_t len = uint32_t(d.item.size());
        std::fwrite(&len, 4, 1, f);
        std::fwrite(d.item.data(), 1, len, f);
        const int32_t c = d.count;
        std::fwrite(&c, 4, 1, f);
        std::fwrite(d.pos, 4, 3, f);
        std::fwrite(d.rot, 4, 4, f);
        std::fwrite(&d.spawn_s, 8, 1, f);
        const uint8_t shape = uint8_t(d.shape);
        std::fwrite(&shape, 1, 1, f);
        // On its way into the bag, it is not in it: it loads falling.
        const uint8_t flags = uint8_t((d.flying || d.pulled ? 1u : 0u) | (d.lit ? 2u : 0u) | (d.stuck ? 4u : 0u) | (d.tossed ? 8u : 0u));   // 2: a thrown torch, burning; 4: a spear, stuck in
        std::fwrite(&flags, 1, 1, f);
        std::fwrite(&d.wear, 4, 1, f);
        if (d.shape == Shape::Grave) {
            const uint32_t olen = uint32_t(d.owner.size());
            std::fwrite(&olen, 4, 1, f);
            std::fwrite(d.owner.data(), 1, olen, f);
            const uint32_t nc = uint32_t(d.contents.size());
            std::fwrite(&nc, 4, 1, f);
            for (const auto& c : d.contents) {
                const uint32_t il = uint32_t(c.item.size());
                std::fwrite(&il, 4, 1, f);
                std::fwrite(c.item.data(), 1, il, f);
                const int32_t cc = c.count;
                std::fwrite(&cc, 4, 1, f);
                std::fwrite(&c.wear, 4, 1, f);
            }
        }
    }
    const bool ok = std::ferror(f) == 0;
    std::fclose(f);
    if (!ok) { error = std::string("could not finish writing ") + path; return false; }
    return true;
}

bool Drops::load(const char* path, uint64_t field_id, std::string& error, bool& mismatch) {
    mismatch = false;
    FILE* f = std::fopen(path, "rb");
    if (!f) { error = std::string("no ") + path; return false; }
    char magic[8] = {};
    uint64_t id = 0;
    uint32_t n = 0;
    if (std::fread(magic, 1, 8, f) != 8 ||
        (std::memcmp(magic, "DROPS001", 8) != 0 && std::memcmp(magic, "DROPS002", 8) != 0 &&
         std::memcmp(magic, "DROPS003", 8) != 0 && std::memcmp(magic, "DROPS004", 8) != 0 &&
         std::memcmp(magic, "DROPS005", 8) != 0)) {
        std::fclose(f);
        error = std::string(path) + " is not a drops save";
        return false;
    }
    if (std::fread(&id, 8, 1, f) != 1 || std::fread(&n, 4, 1, f) != 1) {
        std::fclose(f);
        error = std::string(path) + " is truncated";
        return false;
    }
    if (id != field_id) {
        std::fclose(f);
        mismatch = true;
        error = std::string(path) + " belongs to another world";
        return false;
    }
    clear();
    uint32_t whole = 0;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t len = 0;
        if (std::fread(&len, 4, 1, f) != 1 || len > 128) break;
        std::string item(len, '\0');
        if (len && std::fread(&item[0], 1, len, f) != len) break;
        int32_t c = 0;
        Drop d;
        if (std::fread(&c, 4, 1, f) != 1) break;
        if (std::fread(d.pos, 4, 3, f) != 3) break;
        if (std::fread(d.rot, 4, 4, f) != 4) break;
        if (std::fread(&d.spawn_s, 8, 1, f) != 1) break;
        uint8_t flags = 0;
        if (magic[7] >= '2') {
            uint8_t shape = 0;
            if (std::fread(&shape, 1, 1, f) != 1) break;
            if (shape == 12) shape = uint8_t(Shape::Pouch);   // a garment folded, for a day
            d.shape = shape <= uint8_t(Shape::Fleece) || shape == uint8_t(Shape::Grave) ||
                              shape == uint8_t(Shape::Lump) || shape == uint8_t(Shape::Held) ||
                              shape == uint8_t(Shape::Pouch) ? Shape(shape) : Shape::Bundle;
        }
        if (magic[7] >= '3' && std::fread(&flags, 1, 1, f) != 1) break;
        if (magic[7] >= '5' && std::fread(&d.wear, 4, 1, f) != 1) break;
        if (d.shape == Shape::Grave) {
            if (magic[7] < '4') { ++whole; continue; }   // cannot be: graves began with 004
            uint32_t olen = 0, nc = 0;
            if (std::fread(&olen, 4, 1, f) != 1 || olen > 128) break;
            d.owner.assign(olen, '\0');
            if (olen && std::fread(&d.owner[0], 1, olen, f) != olen) break;
            if (std::fread(&nc, 4, 1, f) != 1 || nc > 1024) break;
            bool bad = false;
            for (uint32_t k = 0; k < nc && !bad; ++k) {
                uint32_t il = 0;
                int32_t cc = 0;
                if (std::fread(&il, 4, 1, f) != 1 || il > 128) { bad = true; break; }
                std::string iid(il, '\0');
                if (il && std::fread(&iid[0], 1, il, f) != il) { bad = true; break; }
                if (std::fread(&cc, 4, 1, f) != 1) { bad = true; break; }
                float cw = 0.0f;
                if (magic[7] >= '5' && std::fread(&cw, 4, 1, f) != 1) { bad = true; break; }
                d.contents.push_back({iid, int(cc), cw});
            }
            if (bad) break;
            d.own_tint = true;
            d.tint[0] = srgb_to_linear(0.46f);
            d.tint[1] = srgb_to_linear(0.46f);
            d.tint[2] = srgb_to_linear(0.44f);
        }
        ++whole;
        d.id = next_id_++;
        d.item = item;
        if (d.shape != Shape::Grave && c <= 0) continue;
        d.count = c;
        d.tossed = (flags & 8u) != 0;
        for (int k = 0; k < 3; ++k) d.prev[k] = d.pos[k];
        if (d.shape == Shape::Held) {
            d.lit = (flags & 2u) != 0;
            d.stuck = (flags & 4u) != 0;
            d.struck = true;          // a load is not a throw
        }
        if (flags & 1u) {
            // Saved mid-flight: it falls the rest of the way from where it
            // was, at rest (ADR-018 decision 4).
            d.flying = true;
            const float zero[3] = {0, 0, 0};
            add_flying_body(d, zero, zero);
            if (!d.body) d.flying = false;
        }
        // Otherwise exactly where it was set down, collider and all: no
        // ground march (the pose is the answer already) and no falling.
        if (!d.flying) add_body(d);
        d_.push_back(d);
    }
    std::fclose(f);
    if (whole < n) error = std::string(path) + " is truncated: " + std::to_string(whole) + " things of " + std::to_string(n);
    return whole == n;
}

}  // namespace engine
