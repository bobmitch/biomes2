#include "engine/trees/felling.h"
#include "engine/world/game_world.h"
#include "engine/world/prop_shapes.h"
#include "engine/physics/physics_world.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace engine {
namespace {

void qrot(const float q[4], const float v[3], float out[3]) {
    // v + 2 w (q x v) + 2 q x (q x v)
    const float tx = 2.0f * (q[1] * v[2] - q[2] * v[1]);
    const float ty = 2.0f * (q[2] * v[0] - q[0] * v[2]);
    const float tz = 2.0f * (q[0] * v[1] - q[1] * v[0]);
    out[0] = v[0] + q[3] * tx + (q[1] * tz - q[2] * ty);
    out[1] = v[1] + q[3] * ty + (q[2] * tx - q[0] * tz);
    out[2] = v[2] + q[3] * tz + (q[0] * ty - q[1] * tx);
}

void qmul(const float a[4], const float b[4], float o[4]) {
    o[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
    o[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
    o[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
    o[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
}

// A point of the model, at (x, y, z) in model metres, in the world.
void model_point(const float pos[3], const float rot[4], float scale, float x, float y, float z,
                 float out[3]) {
    const float l[3] = {x * scale, y * scale, z * scale};
    float r[3];
    qrot(rot, l, r);
    for (int k = 0; k < 3; ++k) out[k] = pos[k] + r[k];
}

// ... and the inverse: a world point in the model's own metres. The
// rotation is a unit quaternion, so its inverse is its conjugate.
void world_point(const float pos[3], const float rot[4], float scale, const float p[3],
                 float out[3]) {
    const float d[3] = {p[0] - pos[0], p[1] - pos[1], p[2] - pos[2]};
    const float inv[4] = {-rot[0], -rot[1], -rot[2], rot[3]};
    float l[3];
    qrot(inv, d, l);
    const float k = 1.0f / ((scale > 1e-4f) ? scale : 1e-4f);
    for (int i = 0; i < 3; ++i) out[i] = l[i] * k;
}

// Squared distance from a point to a segment, and where along it.
float point_seg(const float p[3], const float a[3], const float b[3], float& t) {
    const float d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const float dd = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
    const float w[3] = {p[0] - a[0], p[1] - a[1], p[2] - a[2]};
    t = dd > 1e-8f ? (w[0] * d[0] + w[1] * d[1] + w[2] * d[2]) / dd : 0.0f;
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    const float q[3] = {w[0] - d[0] * t, w[1] - d[1] * t, w[2] - d[2] * t};
    return q[0] * q[0] + q[1] * q[1] + q[2] * q[2];
}

// Closest approach between two segments, and where along each. Ericson,
// "Real-Time Collision Detection", 5.1.9, with the degenerate cases folded
// into the clamps.
float seg_seg(const float p1[3], const float q1[3], const float p2[3], const float q2[3],
              float& s, float& t) {
    float d1[3], d2[3], r[3];
    for (int k = 0; k < 3; ++k) { d1[k] = q1[k] - p1[k]; d2[k] = q2[k] - p2[k]; r[k] = p1[k] - p2[k]; }
    const float a = d1[0] * d1[0] + d1[1] * d1[1] + d1[2] * d1[2];
    const float e = d2[0] * d2[0] + d2[1] * d2[1] + d2[2] * d2[2];
    const float f = d2[0] * r[0] + d2[1] * r[1] + d2[2] * r[2];
    const float c = d1[0] * r[0] + d1[1] * r[1] + d1[2] * r[2];
    const float b = d1[0] * d2[0] + d1[1] * d2[1] + d1[2] * d2[2];
    s = 0.0f; t = 0.0f;
    if (a <= 1e-8f && e <= 1e-8f) {
        // Both degenerate.
    } else if (a <= 1e-8f) {
        t = f / e;
    } else if (e <= 1e-8f) {
        s = -c / a;
    } else {
        const float denom = a * e - b * b;
        s = denom > 1e-8f ? (b * f - c * e) / denom : 0.0f;
        s = s < 0.0f ? 0.0f : (s > 1.0f ? 1.0f : s);
        t = (b * s + f) / e;
        if (t < 0.0f) { t = 0.0f; s = -c / a; }
        else if (t > 1.0f) { t = 1.0f; s = (b - c) / a; }
    }
    s = s < 0.0f ? 0.0f : (s > 1.0f ? 1.0f : s);
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    float u[3];
    for (int k = 0; k < 3; ++k) u[k] = (p1[k] + d1[k] * s) - (p2[k] + d2[k] * t);
    return u[0] * u[0] + u[1] * u[1] + u[2] * u[2];
}

// The way a tree goes over: its own, from its id, so the same tree always
// falls the same way and no two neighbours go together. It is NOT the
// direction of the axe -- a tree falls where it leans, and being able to
// aim one by walking round it made every fall read as a kick.
void topple_heading(uint32_t id, float out[3]) {
    uint32_t h = id * 0x9E3779B1u;
    h ^= h >> 15; h *= 0x85EBCA6Bu; h ^= h >> 13; h *= 0xC2B2AE35u; h ^= h >> 16;
    const float a = float(h & 0xFFFFFFu) / float(0x1000000u) * 6.28318531f;
    out[0] = std::cos(a); out[1] = 0.0f; out[2] = std::sin(a);
}

// The way a tree LEANS, which is the way it goes over. Every tree is
// planted with up to three degrees of lean of its own
// (tree_standing_rotation), so this is already a direction of its own --
// and, hinged at the stump, it is the only direction gravity helps. Felled
// across its lean a tree has to be pushed over its own weight first: a
// 24 m one nudged at 0.05 rad/s against two degrees of lean simply hung
// there, three degrees off upright, for as long as anyone watched.
// False if it stands too straight to tell.
bool topple_lean(const float rot[4], float out[3]) {
    const float up_l[3] = {0.0f, 1.0f, 0.0f};
    float u[3];
    qrot(rot, up_l, u);
    const float l = std::sqrt(u[0] * u[0] + u[2] * u[2]);
    if (l < 0.004f) return false;      // under a quarter of a degree
    out[0] = u[0] / l; out[1] = 0.0f; out[2] = u[2] / l;
    return true;
}

// trees.bin's header: these two, the field id, the stumps, the pieces.
const uint32_t kMagic = 0x45455254u;   // "TREE"
const uint32_t kFormat = 3u;           // 1: logs. 2: unused. 3: stumps and pieces.

// WHAT A FALLING THING HAS STRUCK, in `Piece::struck`: one map for every kind of
// target, so each kind has 32 bits of its own. A tree's key is its id; a log's
// counts up from 0x100000000 (`next_piece_`); then what is built, and players.
const uint64_t kBuildKey = 0x200000000ull;    // + the piece's id
const uint64_t kPlayerKey = 0x300000000ull;   // + the player's id

}  // namespace

bool TreeFelling::ready() const { return world_ && physics_ && shapes_ && !shapes_->trees.empty(); }

int TreeFelling::hits_needed(float trunk_r) const {
    // Two swings and one more per 6 cm of diameter: a birch sapling in a
    // couple, an old oak in about a dozen.
    int n = int(2.0f + (2.0f * trunk_r) / 0.06f + 0.5f);
    return n < 2 ? 2 : (n > 14 ? 14 : n);
}

// The capsule, the end discs, the mass and the health of a band of trunk.
// Everything downstream -- the draw, the body, what a chop does, what E gets
// -- comes from here, so a piece and the half it breaks into are measured
// the same way.
void TreeFelling::piece_geometry(Piece& p) const {
    const TreeShape& m = shapes_->model(p.model);
    float cut_x = 0.0f, cut_z = 0.0f, cut_r = 0.0f;
    m.axis_at(kCutHeight, cut_x, cut_z, cut_r);
    float rlo = 0.0f, rhi = 0.0f;
    m.axis_at(p.lo, p.ax_lo[0], p.ax_lo[1], rlo);
    m.axis_at(p.hi, p.ax_hi[0], p.ax_hi[1], rhi);
    if (cut_r <= 1e-4f) {
        // No profile (an impossible model): fall back to the trunk radius.
        cut_r = rlo = rhi = m.trunk_radius;
        p.cap_lo = p.cap_hi = 0.0f;
    } else {
        p.cap_lo = rlo / cut_r;
        p.cap_hi = rhi / cut_r;
    }
    // The capsule is the thinner end, less the bark the draw hides, so a
    // piece does not stand proud of its own surface at the narrow end.
    const float r_mid = 0.5f * (rlo + rhi);
    p.r = (std::max)(0.04f, (std::min)(rlo, rhi) * p.scale * 0.9f);
    const float len = (std::max)(0.05f, (p.hi - p.lo) * p.scale);
    const float vol = 3.14159265f * r_mid * p.scale * r_mid * p.scale * len;
    p.mass = vol * tune_.wood_density;
    p.max_health = (std::max)(tune_.min_health, vol * tune_.health_per_m3);
    p.wood = (std::max)(1, int(vol * tune_.wood_per_m3 + 0.5f));
}

TreeFelling::Piece* TreeFelling::make_piece(const Piece& from, float lo, float hi, int stage,
                                            const float pos[3], const float rot[4],
                                            const float vel[3], const float spin[3], bool asleep) {
    Piece p;
    p.key = ++next_piece_;
    p.tree = from.tree;
    p.model = from.model;
    p.scale = from.scale;
    p.felled_by = from.felled_by;
    p.stage = stage;
    p.lo = lo;
    p.hi = hi;
    for (int k = 0; k < 3; ++k) p.pos[k] = p.lay_pos[k] = pos[k];
    for (int k = 0; k < 4; ++k) p.rot[k] = p.lay_rot[k] = rot[k];
    piece_geometry(p);
    p.health = p.max_health;
    const float a[3] = {p.ax_lo[0] * p.scale, p.lo * p.scale, p.ax_lo[1] * p.scale};
    const float b[3] = {p.ax_hi[0] * p.scale, p.hi * p.scale, p.ax_hi[1] * p.scale};
    p.body = physics_->add_piece(p.pos, p.rot, p.r, a, b, vel, spin, asleep);
    // EVERY piece is watched, not only a tree on its crown: what a log does
    // against the ground -- landing (dust) and rolling (its trail) -- is read
    // off its contacts. A resting piece's contacts are recorded and nothing
    // reads them; the landing and the roll both gate on its own speed.
    if (p.body) physics_->watch_contacts(p.body, true);
    pieces_[p.key] = p;
    return &pieces_[p.key];
}

void TreeFelling::stream(const std::vector<std::array<float, 2> >& round) {
    if (!ready()) return;
    TreeField& field = world_->tree_field();

    // Trunk colliders: rebuilt when somebody has moved a few metres or the
    // standing set changed. A diff by id, so a tree keeps its body.
    bool moved = round.size() != round_.size() || field.version() != field_version_;
    for (size_t i = 0; i < round.size() && !moved; ++i)
        moved = std::hypot(round[i][0] - round_[i][0], round[i][1] - round_[i][1]) > 3.0f;
    if (moved) {
        round_ = round;
        field_version_ = field.version();
        std::unordered_map<uint32_t, uint32_t> keep;
        const std::vector<worldgen::TreeInstance>& st = field.standing();
        const float r2 = kColliderRadius * kColliderRadius;
        for (size_t i = 0; i < st.size(); ++i) {
            const worldgen::TreeInstance& t = st[i];
            bool close = false;
            for (const std::array<float, 2>& p : round)
                close = close || (t.x - p[0]) * (t.x - p[0]) + (t.z - p[1]) * (t.z - p[1]) <= r2;
            if (!close) continue;
            std::unordered_map<uint32_t, uint32_t>::iterator it = colliders_.find(t.id);
            if (it != colliders_.end()) {
                // Kept while the tree stays put; a tree dropping into a dug
                // hole gets a new capsule at its new base.
                std::unordered_map<uint32_t, float>::iterator yi = collider_y_.find(t.id);
                if (yi != collider_y_.end() && std::fabs(yi->second - t.y) < 0.01f) {
                    keep[t.id] = it->second;
                    colliders_.erase(it);
                    continue;
                }
                physics_->remove_body(it->second);
                colliders_.erase(it);
            }
            float a[3], b[3], r = 0.0f;
            if (!trunk_capsule(t, shapes_->tree(t), shapes_->species[size_t(t.species)].nominal_height, a, b, r)) continue;
            const uint32_t h = physics_->add_static_capsule(a, b, r);
            if (h) { keep[t.id] = h; collider_y_[t.id] = t.y; }
        }
        for (std::unordered_map<uint32_t, uint32_t>::iterator it = colliders_.begin(); it != colliders_.end(); ++it) {
            physics_->remove_body(it->second);
            collider_y_.erase(it->first);
        }
        colliders_.swap(keep);
    }
}

void TreeFelling::step(float dt) {
    if (!ready() || dt <= 0.0f) return;
    run_ease(dt);
    // Every piece as physics has it, the crown of any log that has finished
    // falling, and the rest of one that has stopped moving.
    std::vector<uint64_t> shed;
    for (std::unordered_map<uint64_t, Piece>::iterator it = pieces_.begin(); it != pieces_.end(); ++it) {
        Piece& p = it->second;
        bool active = false;
        physics_->body_pose(p.body, p.pos, p.rot, active);
        lie(p, active);
        p.age += dt;
        // A round that has become wood on the ground: it only has to get
        // out of the way. Nothing else in this loop applies to it.
        if (p.fading) {
            p.fade -= dt / kBilletFade;
            continue;
        }
        float lin[3] = {0, 0, 0}, ang[3] = {0, 0, 0};
        physics_->body_velocity(p.body, lin, ang);
        // How fast its far end is going. For a bare trunk that is its own
        // surface -- a log turning about its length is rolling, which is
        // motion -- but a tree still on its crown turns about its BUTT,
        // which barely moves while the top is doing twenty metres a second.
        const TreeShape& fm = shapes_->model(p.model);
        const float arm = p.crowned ? ((std::max)(fm.top, p.hi) - p.lo) * p.scale : p.r;
        const float sp = std::sqrt(lin[0] * lin[0] + lin[1] * lin[1] + lin[2] * lin[2]) +
                         std::sqrt(ang[0] * ang[0] + ang[1] * ang[1] + ang[2] * ang[2]) * arm;
        if (!active || sp < kRestSpeed) p.slow_s += dt; else p.slow_s = 0.0f;
        // ... unless the player is leaning on it. A shove moves a log far
        // slower than kRestSpeed, so without this the thing being pushed
        // goes to sleep under the player's shoulder every half second.
        if (physics_->push().on && physics_->push().body == p.body) p.slow_s = 0.0f;
        const float up_y = 1.0f - 2.0f * (p.rot[0] * p.rot[0] + p.rot[2] * p.rot[2]);
        const float tilt = std::acos((std::max)(-1.0f, (std::min)(1.0f, up_y))) * 57.29578f;
        if (p.crowned && p.hinge && tilt >= tune_.hinge_release_deg) release_hinge(p);
        // WHAT IT THROWS WHERE IT HITS THE GROUND, at every place along its
        // length rather than at one point. A trunk comes down over about a
        // second and touches in several places as it does -- the butt, the
        // middle, the far end as it slaps over. Each contact against the
        // GROUND (never a prop: a tree tangling in its neighbour throws
        // nothing) that is far enough from the places this piece has
        // already used gets a burst. Remembering them is what keeps a body
        // at rest -- in contact every frame from then on -- from pouring
        // particles out forever. Once it has settled, forget them: a piece
        // knocked about again is a new landing, not the same one
        // continuing.
        //
        // THE DUST IS BACK (2026-12-14), as soft alpha. It was removed on
        // 2026-11-28 because hard alpha spends whole pixels: a `cloud` mote
        // bought its softness by throwing pixels away and only read where
        // dozens overlapped, so a cloud wide enough to be a tree coming down
        // needed motes so big it stopped looking like dust. ADR-013's
        // translucent pass is what it was waiting for, and `dust` is LARGE
        // AND FEW like smoke: a handful of elements a landing, their count
        // and size from the landing's energy (landing_dust), beside the turf
        // and soil the same energy has always decided.
        if (p.slow_s > kDustForget) p.dust_n = 0;
        if (sp > kDustSpeed && p.dust_n < Piece::kDustMarks) {
            const std::vector<PhysicsWorld::Touch>& ts = physics_->touches();
            for (size_t ti = 0; ti < ts.size(); ++ti)
                if (ts[ti].body == p.body && !ts[ti].prop) landed(p, ts[ti].point, sp);
        }
        if (!p.crowned && active) {
            const std::vector<PhysicsWorld::Touch>& ts = physics_->touches();
            bool ground = false;
            for (size_t ti = 0; ti < ts.size() && !ground; ++ti) ground = ts[ti].body == p.body && !ts[ti].prop;
            roll_frame(p, dt, lin, ground);
        }
        if (p.crowned) {
            // The crown comes off the moment it MEETS THE GROUND, which
            // in the open is the first thing a falling tree touches at all.
            // Two things it deliberately does not count:
            //  - a contact on the BOLE. That is the stump the tree is
            //    pivoting on, and the tree that knocked this one down, and
            //    neither takes a twig off the top.
            //  - a contact with another PROP -- a standing trunk, a rock, a
            //    log. A tree falling through a wood tangles with its
            //    neighbours and breaks limbs on them; it does not shed its
            //    whole canopy, and the canopy is also the only part of it
            //    that reaches a tree fifteen metres away. Shedding on those
            //    too, a faller in a close wood was a bare bole by twenty
            //    degrees and could not knock anything down at all.
            // The rest rule and the timer stay behind both, for a tree that
            // ends up hung up in its neighbours and never reaches the
            // ground at all.
            const bool met = crown_touched(p);
            if (met || p.slow_s >= kRestFor || p.age >= tune_.shed_after_s)
                shed.push_back(p.key);
        } else if (p.slow_s >= kRestFor && active && p.held == 0) {
            // Not a piece AFLOAT (ADR-026 phase 0): the sea is moving it,
            // and Jolt sleeps it by itself once the water under it is still.
            if (!physics_->in_water(p.body)) physics_->rest_body(p.body);
            p.slow_s = 0.0f;
        }
    }
    // BEFORE the shed: a tree whose crown has just swept into a neighbour
    // has touched something, so this is the frame it drops that crown, and
    // the blow it struck is the whole tree's.
    impacts_frame();
    for (uint64_t k : shed) {
        std::unordered_map<uint64_t, Piece>::iterator it = pieces_.find(k);
        if (it != pieces_.end()) shed_crown(it->second);
    }

    // The debris: it falls, it stops, it lies there, it goes.
    for (size_t i = 0; i < debris_.size();) {
        Debris& d = debris_[i];
        d.age += dt;
        if (d.body) {
            bool active = true;
            physics_->body_pose(d.body, d.pos, d.rot, active);
            float lin[3] = {0, 0, 0}, ang[3] = {0, 0, 0};
            physics_->body_velocity(d.body, lin, ang);
            const float sp = std::sqrt(lin[0] * lin[0] + lin[1] * lin[1] + lin[2] * lin[2]);
            if (!active || sp < kDebrisSlow) d.slow_s += dt; else d.slow_s = 0.0f;
            if (d.slow_s >= kDebrisSlowFor || d.age >= kDebrisAir) {
                physics_->remove_body(d.body);
                d.body = 0;
                const float tx = d.pos[0] - d.spawn[0], tz = d.pos[2] - d.spawn[2];
                const float travel = std::sqrt(tx * tx + tz * tz);
                ++debris_stats_.stopped;
                debris_stats_.travel_sum += travel;
                debris_stats_.stop_sum += d.age;
                if (travel > debris_stats_.travel_max) debris_stats_.travel_max = travel;
            }
        } else {
            d.still_s += dt;
        }
        if (d.still_s > tune_.debris_rest_s) {
            d.fade -= dt / (std::max)(0.05f, tune_.debris_fade_s);
        }
        if (d.fade <= 0.0f) {
            if (d.body) physics_->remove_body(d.body);
            debris_[i] = debris_.back();
            debris_.pop_back();
            continue;
        }
        ++i;
    }

    // Rounds that have become wood on the ground: once faded out they go,
    // body and all. Erased here rather than in the loop above, which holds
    // iterators into the map.
    for (std::unordered_map<uint64_t, Piece>::iterator it = pieces_.begin(); it != pieces_.end();) {
        if (it->second.fading && it->second.fade <= 0.0f) {
            if (it->second.body) physics_->remove_body(it->second.body);
            it = pieces_.erase(it);
        } else {
            ++it;
        }
    }
}

// What is drawn of all of it: a stump per felled tree, a band of the mesh per
// piece, and a band of the crown per clump of debris.
void TreeFelling::look_stumps(std::vector<TreeGpuInstance>& extra) const {
    for (std::unordered_map<uint32_t, Stump>::const_iterator it = stumps_.begin(); it != stumps_.end(); ++it) {
        const Stump& s = it->second;
        TreeGpuInstance g = {};
        for (int k = 0; k < 3; ++k) g.pos[k] = s.base[k];
        for (int k = 0; k < 4; ++k) g.rot[k] = s.rot[k];
        g.scale = s.scale;
        g.model = s.model;
        g.mode = tree_mode(kTreeStump);
        g.hit_time = -100.0f;
        g.id = s.id;
        g.axis_hi[0] = s.slope[0]; g.axis_hi[1] = s.slope[1];
        extra.push_back(g);
    }
}

bool TreeFelling::look(const LogState& s, float fade, TreeGpuInstance& g) const {
    if (!shapes_ || s.model >= shapes_->trees.size()) return false;
    Piece p;
    p.model = s.model;
    p.scale = s.scale;
    p.lo = s.lo;
    p.hi = s.hi;
    piece_geometry(p);
    g = TreeGpuInstance();
    for (int k = 0; k < 3; ++k) g.pos[k] = s.pos[k];
    for (int k = 0; k < 4; ++k) g.rot[k] = s.rot[k];
    g.scale = s.scale;
    g.model = s.model;
    g.hit_time = -100.0f;
    g.id = s.tree;
    g.mode = tree_mode(s.crowned ? kTreeLog : kTreePiece, fade);
    if (s.crowned) return true;
    g.clip_lo = p.lo;
    g.clip_hi = p.hi;
    g.cap_lo = p.cap_lo;
    g.cap_hi = p.cap_hi;
    g.axis_lo[0] = p.ax_lo[0]; g.axis_lo[1] = p.ax_lo[1];
    g.axis_hi[0] = p.ax_hi[0]; g.axis_hi[1] = p.ax_hi[1];
    return true;
}

// The bands of shed_crown, below.
void TreeFelling::crown_of(const LogState& s, std::vector<Clump>& out) const {
    if (!shapes_ || s.model >= shapes_->trees.size()) return;
    const TreeShape& m = shapes_->model(s.model);
    const int n = tune_.debris_pieces;
    if (n <= 0 || m.top <= s.hi + 0.5f) return;
    for (int i = 0; i < n; ++i) {
        Clump c;
        c.tree = s.tree;
        c.model = s.model;
        c.scale = s.scale;
        c.lo = s.hi + (m.top - s.hi) * float(i) / float(n);
        c.hi = s.hi + (m.top - s.hi) * float(i + 1) / float(n);
        for (int k = 0; k < 4; ++k) c.rot[k] = s.rot[k];
        model_point(s.pos, s.rot, s.scale, 0.0f, 0.5f * (c.lo + c.hi), 0.0f, c.pos);
        c.r = (std::max)(0.3f, (std::min)(m.radius * s.scale * 0.5f, (c.hi - c.lo) * s.scale * 0.45f));
        out.push_back(c);
    }
}

void TreeFelling::look(const Clump& c, float fade, TreeGpuInstance& g) {
    g = TreeGpuInstance();
    const float off_local[3] = {0.0f, 0.5f * (c.lo + c.hi) * c.scale, 0.0f};
    float off[3];
    for (int k = 0; k < 4; ++k) g.rot[k] = c.rot[k];
    qrot(g.rot, off_local, off);
    for (int k = 0; k < 3; ++k) g.pos[k] = c.pos[k] - off[k];
    g.scale = c.scale;
    g.model = c.model;
    g.mode = tree_mode(kTreeDebris, fade);
    g.hit_time = -100.0f;
    g.id = c.tree;
    g.clip_lo = c.lo;
    g.clip_hi = c.hi;
}

void TreeFelling::draw_list(std::vector<TreeGpuInstance>& extra) const {
    extra.clear();
    extra.reserve(stumps_.size() + pieces_.size() + debris_.size());
    look_stumps(extra);
    for (std::unordered_map<uint64_t, Piece>::const_iterator it = pieces_.begin(); it != pieces_.end(); ++it) {
        const Piece& p = it->second;
        TreeGpuInstance g = {};
        for (int k = 0; k < 3; ++k) g.pos[k] = p.pos[k];
        for (int k = 0; k < 4; ++k) g.rot[k] = p.rot[k];
        physics_->body_drawn(p.body, g.pos, g.rot);
        eased(p, g.pos, g.rot);
        g.scale = p.scale;
        g.model = p.model;
        g.hit_time = p.hit_time;
        g.id = p.tree;
        if (p.crowned) {
            // Still a whole tree above the cut: crown and all, as it falls.
            g.mode = tree_mode(kTreeLog);
        } else {
            g.mode = tree_mode(kTreePiece, p.fade);
            g.clip_lo = p.lo;
            g.clip_hi = p.hi;
            g.cap_lo = p.cap_lo;
            g.cap_hi = p.cap_hi;
            g.axis_lo[0] = p.ax_lo[0]; g.axis_lo[1] = p.ax_lo[1];
            g.axis_hi[0] = p.ax_hi[0]; g.axis_hi[1] = p.ax_hi[1];
        }
        extra.push_back(g);
    }
    for (size_t i = 0; i < debris_.size(); ++i) {
        const Debris& d = debris_[i];
        TreeGpuInstance g = {};
        // d.pos is the band's middle; the instance wants the model's origin.
        const float off_local[3] = {0.0f, 0.5f * (d.lo + d.hi) * d.scale, 0.0f};
        float off[3];
        for (int k = 0; k < 3; ++k) g.pos[k] = d.pos[k];
        for (int k = 0; k < 4; ++k) g.rot[k] = d.rot[k];
        physics_->body_drawn(d.body, g.pos, g.rot);
        qrot(g.rot, off_local, off);
        for (int k = 0; k < 3; ++k) g.pos[k] -= off[k];
        g.scale = d.scale;
        g.model = d.model;
        g.mode = tree_mode(kTreeDebris, d.fade);
        g.hit_time = -100.0f;
        g.id = d.tree;
        g.clip_lo = d.lo;
        g.clip_hi = d.hi;
        extra.push_back(g);
    }
}

void TreeFelling::clear() {
    if (!physics_) return;
    for (auto& p : pieces_) {
        release_hinge(p.second);
        if (p.second.body) physics_->remove_body(p.second.body);
    }
    for (Debris& d : debris_) if (d.body) physics_->remove_body(d.body);
    for (auto& s : stumps_) {
        if (s.second.body) physics_->remove_body(s.second.body);
        world_->tree_field().set_felled(s.first, false);
    }
    pieces_.clear();
    debris_.clear();
    stumps_.clear();
    damage_.clear();
    touched_.everything();
    dropped_.clear();
    impacts_.clear();
    player_hits_.clear();
    build_hits_.clear();
}

void TreeFelling::set_player(const float feet[3], float height, float radius) {
    Body b;
    for (int k = 0; k < 3; ++k) b.feet[k] = feet[k];
    b.height = height;
    b.radius = radius;
    bodies_.assign(1, b);
}

// Has anything touched this tree ABOVE its bole since the last step? The
// contact comes back in world metres, so it is taken into the model's own
// frame and compared with the band the crown occupies: `hi` is the top of
// the bole, everything over it is branches.
//
// Why not any contact at all. A hinged tree pivots against its own stump on
// the way over, and a tree knocked down by another is struck on its TRUNK by
// the faller -- both are contacts, and neither takes a twig off the top.
bool TreeFelling::crown_touched(const Piece& p) const {
    if (!p.body) return false;
    const std::vector<PhysicsWorld::Touch>& ts = physics_->touches();
    for (size_t i = 0; i < ts.size(); ++i) {
        if (ts[i].body != p.body || ts[i].prop) continue;
        float local[3];
        world_point(p.pos, p.rot, p.scale, ts[i].point, local);
        if (local[1] > p.hi) return true;
    }
    return false;
}

// A tree whose crown has met something lets it go: the body becomes the
// bole's capsule alone (same pose, same motion), and the crown above it
// becomes a few clumps thrown along the way the tree was already going.
// The trunk slips off its stump once it is far enough over: past the
// release angle the hinge is a lie, and holding it there would stand the
// butt up in the air for the whole rest of the fall.
void TreeFelling::release_hinge(Piece& p) {
    if (!p.hinge) return;
    physics_->remove_hinge(p.hinge);
    p.hinge = 0;
    physics_->set_body_damping(p.body, 0.1f, 0.6f);   // what a landing log wants
}

// A LANDING'S DUST, from its energy and nothing else. Half m v squared runs
// from a few hundred joules (a round of firewood dropped) to tens of
// kilojoules (a bole slapping down), and the eye reads that range on a LOG
// scale -- twice the energy is not twice the cloud -- so the count and the
// size both follow log10 of it: 2 small elements at 300 J, six large ones
// from 50 kJ up. Lifted by half an element so the card is not half buried
// (the soft intersection would fade that half to nothing).
// SIX AND NOT NINE, because what a cloud costs is FILL: at 4K, nine
// elements six metres off cost the translucent pass 0.44 ms, and the same
// row stacked 54 deep 2.6 ms. Fewer and larger covers the same ground for
// less overdraw, and a tree lands at up to six places (kDustMarks).
void TreeFelling::landing_dust(const float q[3], float joules, float spread) {
    if (joules < 150.0f) return;
    const float t = (std::max)(0.0f, (std::min)(1.0f, std::log10(joules / 300.0f) / 2.22f));
    // ...and is HEARD, on the same log scale: a billet's thud to a bole's
    // slam (docs/adr-020-audio.md). The event's cooldown keeps a tree that
    // touches down at six places a frame from playing six times.
    if (show_.sound) show_.sound("log_land", q, 0.35f + 0.65f * t);
    const int n = 2 + int(t * 4.0f + 0.5f);
    const float size = 0.6f + 1.0f * t;
    const float at[3] = {q[0], q[1] + 0.45f * size, q[2]};
    const float up[3] = {0.0f, 1.0f, 0.0f};
    const int got = burst("dust", at, up, spread, size, n);
    if (got > 0) { ++fx_.landing_bursts; fx_.landing_dust += got; }
}

// It has met the ground at `q`, its fastest end doing `sp` m/s.
void TreeFelling::landed(Piece& p, const float q[3], float sp) {
    if (sp <= kDustSpeed || p.dust_n >= Piece::kDustMarks) return;
    bool used = false;
    for (int m = 0; m < p.dust_n && !used; ++m) {
        const float ddx = q[0] - p.dust_at[m][0], ddy = q[1] - p.dust_at[m][1],
                    ddz = q[2] - p.dust_at[m][2];
        used = ddx * ddx + ddy * ddy + ddz * ddz < kDustApart * kDustApart;
    }
    if (used) return;
    for (int m = 0; m < 3; ++m) p.dust_at[p.dust_n][m] = q[m];
    ++p.dust_n;
    const float at[3] = {q[0], q[1] + 0.08f, q[2]};
    const float up[3] = {0.0f, 1.0f, 0.0f};
    // Scattered over about the trunk's own width, so it is a
    // line along the log and not a point under it.
    const float spread = (std::max)(p.r, 0.15f) * 2.0f;
    const float joules = 0.5f * p.mass * sp * sp;
    // WHAT COMES UP is the energy's business -- half m v
    // squared on the piece's own mass at the contact, not its
    // speed, because a three-tonne oak and a billet arriving at
    // the same speed are not the same event. The same
    // arithmetic would serve any dynamic body the engine
    // watches; today that is felled wood, which is everything
    // with a body of its own. Below kTurfJoules a landing now
    // throws nothing at all: that band was the dust.
    landing_dust(q, joules, spread);
    if (joules > kTurfJoules)
        burst("grass_blade", at, up, spread);
    if (joules > kDirtJoules)
        burst("dirt", at, up, spread);
}

// A ROLLING LOG'S TRAIL, paid for by what it LOSES to the ground. A log on
// the ground is an eight-sided prism (see Felling: it stops on any slope
// under pi/8), and what slows a polygon rolling is lifting itself over each
// edge -- a resistance of about tan(pi/8) m g, so the power it is shedding
// is that times its speed. Spend it in bursts of kRollJoules: a 380 kg half
// rolling at 1 m/s throws about one a second, a round shoved at a walk none
// worth seeing, and a bole tumbling down a hill a steady stream. The speed
// gate is the rest rule's own, so a log at rest -- in contact every frame --
// owes nothing.
//
// MOSTLY GRIT, which is the ground's own specks off the boot and costs the
// cutout pool; DUST only every other burst and small, because the
// translucent budget is shared with every plume in frame (particle_sort.h)
// and a roll can last many seconds.
void TreeFelling::roll_frame(Piece& p, float dt, const float lin[3], bool ground) {
    static const float kRollJoules = 1200.0f;   // what one burst costs
    static const float kRollGap = 0.22f;        // seconds between bursts, at most
    p.roll_cool = (std::max)(0.0f, p.roll_cool - dt);
    const float v = std::sqrt(lin[0] * lin[0] + lin[1] * lin[1] + lin[2] * lin[2]);
    if (v < kRestSpeed) { p.roll_owed = 0.0f; return; }
    // ON THE GROUND, OR LATELY. The contact listener reports a contact
    // when it BEGINS (physics_world.cpp's OnContactAdded), and a prism
    // rolling across terrain starts a new one only as it crosses onto
    // another triangle -- so "touched this frame" was true one frame in
    // several and the first trail counted a quarter of the loss. A piece is
    // on the ground if it met it in the last kRollGround seconds; in the air
    // longer than that, or lying on other logs, it owes nothing.
    static const float kRollGround = 0.3f;
    if (ground) p.ground_s = 0.0f;
    p.ground_s += dt;
    if (p.ground_s > kRollGround + dt) return;
    // Where: under the log, somewhere along it (the burst's own scatter does
    // the rest). A contact point from a frame ago is behind a log doing
    // several metres a second.
    float q[3];
    {
        const float u = float((fx_.roll_bursts * 7 + int(p.key)) % 10) / 9.0f;
        float a[3], b[3];
        model_point(p.pos, p.rot, p.scale, p.ax_lo[0], p.lo, p.ax_lo[1], a);
        model_point(p.pos, p.rot, p.scale, p.ax_hi[0], p.hi, p.ax_hi[1], b);
        for (int k = 0; k < 3; ++k) q[k] = a[k] + (b[k] - a[k]) * (0.15f + 0.7f * u);
        q[1] -= p.r;
    }
    const float lost = 0.41421356f * p.mass * 9.81f * v * dt;
    p.roll_owed += lost;
    fx_.roll_joules += lost;
    if (p.roll_owed < kRollJoules || p.roll_cool > 0.0f) return;
    p.roll_owed = (std::min)(p.roll_owed - kRollJoules, kRollJoules);   // no backlog
    p.roll_cool = kRollGap;
    // Kicked up and back along the way it is going.
    const float hl = std::sqrt(lin[0] * lin[0] + lin[2] * lin[2]);
    const float bx = hl > 1e-3f ? -lin[0] / hl : 0.0f, bz = hl > 1e-3f ? -lin[2] / hl : 0.0f;
    const float kick[3] = {bx * 0.6f, 1.0f, bz * 0.6f};
    const float at[3] = {q[0], q[1] + 0.05f, q[2]};
    const float spread = (std::max)(p.r, 0.12f);
    const int grit = burst("grit", at, kick, spread, 1.0f, 6);
    int dust = 0;
    if ((fx_.roll_bursts & 1) == 0) {
        const float size = (std::min)(0.75f, 0.35f + 0.12f * v);
        const float dat[3] = {q[0], q[1] + 0.45f * size, q[2]};
        dust = burst("dust", dat, kick, spread, size, 1);
    }
    ++fx_.roll_bursts;
    fx_.roll_grit += grit;
    fx_.roll_dust += dust;
}

// A ROUND BURSTING INTO FIREWOOD. The round fades over kBilletFade and a
// bundle is left where it stood; this is what makes that read as the log
// coming APART rather than switching off. Splinters and bark thrown OUTWARD
// all round the round's own axis (a `disc` about it -- the log bursting
// open, where an axe bite's chips fly back at the swinger), and a pale
// puff of sawdust over the middle that sinks as the round fades, so the
// round seems to dissolve into it and leave the bundle behind.
void TreeFelling::firewood_burst(const Piece& q, const float centre[3]) {
    float a[3], b[3];
    model_point(q.pos, q.rot, q.scale, q.ax_lo[0], q.lo, q.ax_lo[1], a);
    model_point(q.pos, q.rot, q.scale, q.ax_hi[0], q.hi, q.ax_hi[1], b);
    float ax[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const float al = std::sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
    if (al < 1e-3f) { ax[0] = 0.0f; ax[1] = 1.0f; ax[2] = 0.0f; }
    else for (int k = 0; k < 3; ++k) ax[k] /= al;
    // Scattered over the round's own half length, so a long round sprays
    // along all of it.
    const float spread = (std::max)(q.r, 0.5f * al * 0.6f);
    ++fx_.firewood_rounds;
    fx_.splinters += burst("splinter", centre, ax, spread);
    fx_.bark_flakes += burst("bark_flake", centre, ax, spread);
    const float up[3] = {0.0f, 1.0f, 0.0f};
    const float puff = (std::max)(0.6f, (std::min)(1.4f, q.r / 0.15f));
    fx_.sawdust += burst("sawdust", centre, up, q.r, puff);
}

void TreeFelling::crown_breaks(const float at[3], float r) {
    const float down[3] = {0.0f, -1.0f, 0.0f};
    fx_.crown_leaves += burst("leaf", at, down, r, 1.0f, 18);
}

int TreeFelling::rounds_of(float len) const {
    int n = (std::max)(1, tune_.billets);
    while (float(n) * tune_.billet_max_m < len && n < 6) ++n;
    return n;
}

// Seen, and not done here: into the rounds billet() makes of it.
void TreeFelling::comes_apart(const LogState& l) {
    if (!shapes_ || l.model >= shapes_->trees.size()) return;
    Piece p;
    p.model = l.model;
    p.scale = l.scale;
    for (int k = 0; k < 3; ++k) p.pos[k] = l.pos[k];
    for (int k = 0; k < 4; ++k) p.rot[k] = l.rot[k];
    const int n = rounds_of((l.hi - l.lo) * l.scale);
    for (int i = 0; i < n; ++i) {
        p.lo = l.lo + (l.hi - l.lo) * float(i) / float(n);
        p.hi = l.lo + (l.hi - l.lo) * float(i + 1) / float(n);
        piece_geometry(p);
        float mid[3];
        model_point(p.pos, p.rot, p.scale, 0.5f * (p.ax_lo[0] + p.ax_hi[0]), 0.5f * (p.lo + p.hi), 0.5f * (p.ax_lo[1] + p.ax_hi[1]), mid);
        firewood_burst(p, mid);
    }
}

int TreeFelling::fruit_of(uint32_t tree, int species) const {
    if (!shapes_ || species < 0 || size_t(species) >= shapes_->species.size()) return 0;
    const PropShapes::Species& s = shapes_->species[size_t(species)];
    if (s.fruit.empty()) return 0;
    uint64_t h = uint64_t(tree) * 0x9E3779B97F4A7C15ull + 0x0117E5ull;
    h = (h ^ (h >> 30)) * 0xBF58476D1CE4E5B9ull;
    h = (h ^ (h >> 27)) * 0x94D049BB133111EBull;
    h ^= h >> 31;
    if (float(h & 0xFFFFFFu) / 16777216.0f >= s.fruit_chance) return 0;
    return s.fruit_min + int((h >> 32) % uint64_t(s.fruit_max - s.fruit_min + 1));
}

// Out of the middle of the crown, going the way that part of the tree was. Called while
// it still has its crown and its body.
void TreeFelling::bear(const Piece& p) {
    const int species = int(p.model / kTreeVariants), n = fruit_of(p.tree, species);
    if (n <= 0) return;
    Fruit f;
    f.item = shapes_->species[size_t(species)].fruit;
    f.count = n;
    float pos[3], rot[4];
    bool active = false;
    physics_->body_pose(p.body, pos, rot, active);
    model_point(pos, rot, p.scale, 0.0f, 0.5f * (p.hi + (std::max)(p.hi, shapes_->model(p.model).top)), 0.0f, f.pos);
    physics_->body_point_velocity(p.body, f.pos, f.vel);
    for (int k = 0; k < 3; ++k) f.vel[k] *= tune_.debris_toss;
    // Against the ground by now: up clear of it, or it starts under the grass.
    f.pos[1] = (std::max)(f.pos[1], world_->ground_below(f.pos[0], f.pos[2], f.pos[1] + 3.0f) + 0.4f);
    fruit_.push_back(f);
}

void TreeFelling::shed_crown(Piece& p) {
    release_hinge(p);
    bear(p);
    const TreeShape& m = shapes_->model(p.model);
    float vel[3] = {0, 0, 0}, spin[3] = {0, 0, 0};
    bool active = false;
    physics_->body_velocity(p.body, vel, spin);
    physics_->body_pose(p.body, p.pos, p.rot, active);
    // The bole's new body turns about ITS OWN centre, which is metres down
    // the trunk from the whole tree's. Handed the whole tree's velocity it
    // would be given the speed of a point it no longer contains -- which,
    // now that the crown comes off mid-fall rather than off a log lying
    // still, is the difference between a trunk settling and one launched.
    float mid[3];
    model_point(p.pos, p.rot, p.scale, 0.5f * (p.ax_lo[0] + p.ax_hi[0]),
                0.5f * (p.lo + p.hi), 0.5f * (p.ax_lo[1] + p.ax_hi[1]), mid);
    physics_->body_point_velocity(p.body, mid, vel);
    p.crowned = false;
    physics_->watch_contacts(p.body, false);
    physics_->remove_body(p.body);
    const float a[3] = {p.ax_lo[0] * p.scale, p.lo * p.scale, p.ax_lo[1] * p.scale};
    const float b[3] = {p.ax_hi[0] * p.scale, p.hi * p.scale, p.ax_hi[1] * p.scale};
    p.body = physics_->add_piece(p.pos, p.rot, p.r, a, b, vel, spin, false);
    // Still watched: the bole is usually only halfway down when its crown
    // comes off, and its butt slapping down is the landing's biggest dust.
    if (p.body) physics_->watch_contacts(p.body, true);

    // The crown: everything above the bole, in equal bands. Each goes where
    // it was already going -- the body's own velocity at that point -- so
    // the crown carries on with the fall instead of dropping on the stump.
    const float top = m.top;
    const int n = tune_.debris_pieces;
    if (n <= 0 || top <= p.hi + 0.5f) return;
    for (int i = 0; i < n; ++i) {
        Debris d;
        d.tree = p.tree;
        d.model = p.model;
        d.scale = p.scale;
        d.lo = p.hi + (top - p.hi) * float(i) / float(n);
        d.hi = p.hi + (top - p.hi) * float(i + 1) / float(n);
        for (int k = 0; k < 4; ++k) d.rot[k] = p.rot[k];
        // The sphere stands at the band's own middle, so `pos` -- which is
        // the MODEL's origin, as every tree instance's is -- is that point
        // less the band's offset turned into the world.
        const float mid = 0.5f * (d.lo + d.hi);
        float centre[3];
        model_point(p.pos, p.rot, p.scale, 0.0f, mid, 0.0f, centre);
        // Thrown along the way it was going, at debris_toss of the speed
        // that part of the tree had -- which, now that the crown comes off
        // against the ground rather than off a log already lying still, is
        // most of a tip doing eight metres a second: the clumps scatter
        // ahead of the fall (1.2-1.6 m, worst 1.9) rather than spill off a
        // trunk that has stopped.
        // The point velocity of the BOLE's body, extrapolated to where the
        // crown was: a rigid body's field is v + w x r wherever r points, so
        // this is the speed that part of the tree had the instant before it
        // came apart.
        float pv[3] = {0, 0, 0};
        physics_->body_point_velocity(p.body, centre, pv);
        for (int k = 0; k < 3; ++k) pv[k] *= tune_.debris_toss;
        // A clump is as wide as the crown reaches at its height, and never
        // wider than half the gap to the next one: at 0.75 of the band the
        // three overlapped deeply, shoved each other apart for ever and
        // kept knocking the log, which never came to rest.
        const float band = (d.hi - d.lo) * p.scale;
        const float r = (std::min)(m.radius * p.scale * 0.5f, band * 0.45f);
        for (int k = 0; k < 3; ++k) d.pos[k] = d.spawn[k] = centre[k];
        d.body = physics_->add_debris(centre, d.rot, (std::max)(0.3f, r), 6.0f, pv, spin);
        if (d.body) debris_.push_back(d);
        // The crown breaking up against the ground throws its leaves: a
        // burst from each clump as it comes away, spread over the clump.
        crown_breaks(centre, r);
    }
}

TreeFelling::Piece* TreeFelling::fell(uint32_t id, uint32_t model, float scale, const float base[3],
                                      const float stand_rot[4], const float away[3], bool knocked,
                                      bool uprooted) {
    const TreeShape& m = shapes_->model(model);
    const float s = scale;
    const float r = m.trunk_radius * s * 0.85f;

    // The tree stops standing: out of the field's list, its collider gone.
    world_->tree_field().set_felled(id, true);
    damage_.erase(id);
    touched_.note(id);
    std::unordered_map<uint32_t, uint32_t>::iterator c = colliders_.find(id);
    if (c != colliders_.end()) { physics_->remove_body(c->second); colliders_.erase(c); }

    // The stump: a short static capsule whose top is the cut.
    Stump st;
    st.id = id;
    st.model = model;
    st.scale = s;
    for (int k = 0; k < 3; ++k) st.base[k] = base[k];
    for (int k = 0; k < 4; ++k) st.rot[k] = stand_rot[k];
    st.r = r;
    st.top = kCutHeight * s;
    // The stump keeps the standing tree's bent flare, or it would jump the
    // moment the tree came down.
    if (!no_flare_bend()) world_->tree_field().ground_slope(id, base[0], base[2], st.slope);
    // Uprooted (a blast): nothing is left standing in the ground, which is
    // about to be dug out from under where a stump would be.
    if (!uprooted && !stumps_.count(id)) {
        const float a[3] = {base[0], base[1] - 0.4f, base[2]};
        const float b[3] = {base[0], base[1] + kCutHeight * s - r, base[2]};
        st.body = physics_->add_static_capsule(a, b, r);
        stumps_[id] = st;
    }

    // The log: the bole, from a radius above the cut -- so it rests ON the
    // stump rather than inside it -- to where the crown begins, or half the
    // height, whichever is higher; a fir's crown starts low.
    Piece seed;
    seed.tree = id;
    seed.model = model;
    seed.scale = s;
    const float y0 = (uprooted ? 0.0f : kCutHeight) + (r + 0.02f) / (std::max)(0.05f, s);
    const float y1 = (std::max)((std::max)(m.crown_base, 0.5f * m.top), y0 + 0.5f / (std::max)(0.05f, s));
    // The axis it goes over about: up x away, horizontal, square to the
    // way it is falling. The nudge is tiny -- just enough to break an
    // upright tree's equilibrium, since a pendulum balanced exactly on its
    // end never falls -- and gravity does the rest, slowly at first and
    // faster as it goes. 0.35 rad/s here read as a shove.
    const float axis[3] = {away[2], 0.0f, -away[0]};
    // A CUT tree only needs breaking out of the vertical: it is going the
    // way it already leans and gravity does the rest, slowly at first and
    // faster as it goes over. A KNOCKED one is being driven somewhere it
    // may not want to go -- across its own lean, which a hinge at the
    // stump would simply refuse, leaving it standing at three degrees for
    // as long as anyone watched -- so it is thrown instead, which is what
    // being hit by three tonnes of oak amounts to.
    const float k = knocked ? tune_.knock_spin_rad_s : tune_.topple_spin_rad_s;
    const float spin[3] = {axis[0] * k, 0.0f, axis[2] * k};
    const float none[3] = {0, 0, 0};
    Piece* p = make_piece(seed, y0, y1, 0, base, stand_rot, none, none, true);
    if (!p) return nullptr;
    // Mid-fall it is still a whole tree, so its body is the WHOLE TRUNK,
    // cut to top -- which is also exactly what is drawn until the crown
    // sheds. It used to be the bole plus a sphere for the crown, and that
    // sphere is 5.7 m across on a big tree and sits 15 m up, right where
    // its neighbours' own trunk capsules are: a tree in a wood was created
    // already jammed against three of them. As a free body it shoved its
    // way out, which was half of why the butt jumped; pinned to its stump
    // it simply could not fall at all (3 degrees after ten seconds). A
    // trunk-thick capsule passes between its neighbours' crowns, which
    // carry no collision anyway, and still meets their TRUNKS, which is
    // the collision worth having. The length is the whole tree's, so it
    // swings on the hinge at a 24 m tree's rate rather than a 6 m bole's --
    // but the MASS over the bole is only crown_mass_share of it, because
    // branches and leaves are mostly air and a solid trunk-thick crown put
    // the centre of mass at half the height instead of a third.
    physics_->remove_body(p->body);
    p->crowned = true;
    const float trunk_top = m.trunk_top();
    p->body = physics_->add_log(p->pos, p->rot, p->r, y0 * s, y1 * s,
                                (std::max)(trunk_top, y1) * s, tune_.crown_mass_share,
                                spin, false);
    // Watched, so the first thing its crown meets takes the crown off.
    if (p->body) physics_->watch_contacts(p->body, true);
    // ... and it PIVOTS ON ITS STUMP while it goes. Without this the log is
    // a free body turning about its own centre of mass, halfway up the
    // trunk, so the butt swings out from under it the instant it is cut.
    if (!knocked && st.body && p->body) {
        p->hinge = physics_->add_hinge(p->body, st.body, base, axis);
        // ... and nothing damps a tree going over. The 0.6 a resting log
        // wants is the dominant term near the vertical, where gravity's
        // torque is almost nothing: it held a 24 m tree at 3 degrees for
        // ten seconds. `release_hinge` puts it back.
        if (p->hinge) physics_->set_body_damping(p->body, 0.05f, 0.02f);
    }
    return p;
}

TreeFelling::BlastResult TreeFelling::blast(const float c[3], float uproot_r, float knock_r, float speed) {
    BlastResult out;
    if (!ready()) return out;
    // A copy: felling takes each tree out of the field's standing list.
    const std::vector<worldgen::TreeInstance> st = world_->tree_field().standing();
    for (const worldgen::TreeInstance& t : st) {
        const float dx = t.x - c[0], dz = t.z - c[2];
        const float d = std::sqrt(dx * dx + dz * dz);
        if (d > knock_r) continue;
        float away[3] = {1.0f, 0.0f, 0.0f};
        if (d > 1e-3f) { away[0] = dx / d; away[2] = dz / d; }
        const float s = shapes_->scale(t);
        float rot[4];
        tree_standing_rotation(t, rot);
        const float base[3] = {t.x, t.y, t.z};
        const uint32_t model = t.species * kTreeVariants + (t.variant % kTreeVariants);
        if (d > uproot_r) {
            if (fell(t.id, model, s, base, rot, away, true)) ++out.knocked;
            continue;
        }
        Piece* p = fell(t.id, model, s, base, rot, away, true, true);
        if (!p || !p->body) continue;
        // Hardest at the middle, half that at the rim; a little more up
        // than out, so nothing near the centre is driven into the ground
        // before it goes; and a per-tree share, so a wood does not leave in
        // one sheet. The tumble is about the axis square to `away`, top
        // first outward.
        const float u = float((t.id * 2654435761u) >> 8) / 16777216.0f;
        const float f = speed * (1.0f - 0.5f * d / (std::max)(uproot_r, 1.0f)) * (0.75f + 0.5f * u);
        const float lin[3] = {away[0] * f * 0.8f, f, away[2] * f * 0.8f};
        const float w = 0.6f + 1.2f * u;
        const float ang[3] = {away[2] * w, 0.0f, -away[0] * w};
        physics_->set_body_velocity(p->body, lin, ang);
        ++out.uprooted;
    }
    return out;
}

bool TreeFelling::fell_toward(uint32_t id, const float dir[3], bool knocked) {
    if (!ready()) return false;
    const std::vector<worldgen::TreeInstance>& st = world_->tree_field().standing();
    for (size_t i = 0; i < st.size(); ++i) {
        if (st[i].id != id) continue;
        const worldgen::TreeInstance t = st[i];
        const float s = shapes_->scale(t);
        float away[3] = {dir[0], 0.0f, dir[2]};
        const float al = std::sqrt(away[0] * away[0] + away[2] * away[2]);
        if (al > 1e-4f) { away[0] /= al; away[2] /= al; } else { away[0] = 1.0f; }
        float rot[4];
        tree_standing_rotation(t, rot);
        const float base[3] = {t.x, t.y, t.z};
        fell(t.id, t.species * kTreeVariants + (t.variant % kTreeVariants), s, base, rot, away, knocked);
        return true;
    }
    return false;
}

// WHAT IT DOES TO SOMEBODY, and to everything else. hit_bodies and fall_on share the
// arithmetic of a blow with impacts_frame.
//
// A felled trunk on its way somewhere: the line of it, and its crown while it has one.
struct TreeFelling::Swung { float a[3], b[3], r = 0.0f, mass = 0.0f, crown_c[3] = {0, 0, 0}, crown_r = 0.0f; };
struct TreeFelling::Hit { float at[3]; float onto[3]; float n[3]; float speed; float mass; float energy; bool crown; };

namespace {
// Does the faller meet the segment [c, d] of something `target_r`
// thick, and if so with what? `at` is where it touched, `n` the way
// the blow pushes, and the energy is the closing speed along n
// against the mass the body meets there. `speed_at` and `mass_at` are the
// body's, or worked out from how it was seen to move (fall_on).
template <class F, class Speed, class Mass, class H>
bool strike(const F& f, const player::LogTuning& tune, const float c[3], const float d[3], float target_r,
            const Speed& speed_at, const Mass& mass_at, H& h) {
    float u = 0.0f, v = 0.0f;
    const float d2 = seg_seg(f.a, f.b, c, d, u, v);
    const float hit_r = f.r + target_r;
    bool touched = d2 <= hit_r * hit_r;
    float onto[3];
    h.crown = false;
    if (touched) {
        for (int k = 0; k < 3; ++k) h.at[k] = f.a[k] + (f.b[k] - f.a[k]) * u;
        for (int k = 0; k < 3; ++k) onto[k] = c[k] + (d[k] - c[k]) * v;
    } else if (f.crown_r > 0.05f) {
        // The CROWN is what usually reaches: a tree toppling about
        // its butt comes down on its branches, and they stop it at
        // about 15 degrees past the diagonal, so the trunk line
        // never descends onto a neighbour's own trunk at all.
        float w = 0.0f;
        const float cd2 = point_seg(f.crown_c, c, d, w);
        if (cd2 > (f.crown_r + target_r) * (f.crown_r + target_r)) return false;
        touched = true;
        h.crown = true;
        for (int k = 0; k < 3; ++k) h.at[k] = f.crown_c[k];
        for (int k = 0; k < 3; ++k) onto[k] = c[k] + (d[k] - c[k]) * w;
    }
    if (!touched) return false;
    for (int k = 0; k < 3; ++k) h.onto[k] = onto[k];
    // How fast it was going THERE -- a tree turning about its base
    // has a still butt and a fast top -- and how much of that is
    // INTO what it hit rather than past it.
    float pv[3];
    if (!speed_at(h.at, pv)) return false;
    // The blow is the part of that going INTO what it met: the
    // closing speed along the line between them. A crown sweeping
    // PAST a trunk at the same height closes on it hardly at all,
    // where its full speed used to count in full; a crown coming
    // down on a shorter tree finds the top of that trunk below it,
    // so the line tilts upward and the fall's own speed is the blow.
    float n[3];
    for (int k = 0; k < 3; ++k) n[k] = onto[k] - h.at[k];
    const float nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (nl < 1e-3f) {
        // Dead centre: take the way it is travelling as the push.
        const float pl = std::sqrt(pv[0] * pv[0] + pv[1] * pv[1] + pv[2] * pv[2]);
        if (pl < 1e-3f) return false;
        for (int k = 0; k < 3; ++k) n[k] = pv[k] / pl;
    } else {
        for (int k = 0; k < 3; ++k) n[k] /= nl;
    }
    h.speed = pv[0] * n[0] + pv[1] * n[1] + pv[2] * n[2];
    if (h.speed < tune.impact_min_speed) return false;
    // Which way it is SHOVED is the way the faller is travelling,
    // flattened -- a tree goes over sideways, never down.
    const float hl = std::sqrt(pv[0] * pv[0] + pv[2] * pv[2]);
    if (hl > 1e-3f) { h.n[0] = pv[0] / hl; h.n[1] = 0.0f; h.n[2] = pv[2] / hl; }
    else { h.n[0] = n[0]; h.n[1] = 0.0f; h.n[2] = n[2]; }
    // The mass it meets there. The fallback is the old flat half of
    // the trunk, so a body physics cannot read still does something
    // -- and the report prints the mass, so it shows if it happens.
    if (!mass_at(h.at, n, h.mass) || h.mass <= 0.0f) h.mass = 0.5f * f.mass;
    h.energy = 0.5f * h.mass * h.speed * h.speed;
    // A GRAZE does nothing, and -- this is the point -- does not use
    // up the pair's one blow. A crown is six metres across and is
    // already pressed against its neighbours while the tree stands,
    // so the first contact of a fall is never the blow: it is the
    // tree leaning on what it was leaning on. Marked struck there,
    // every tree spent its blow at 2-3 m/s in the first fifth of a
    // second and the real landing counted for nothing. A blow worth
    // less than ONE SWING OF THE AXE is that graze -- bark, twigs
    // and spring take it -- so it is not recorded at all, and the
    // same pair is asked again next frame, when the crown is coming
    // down faster.
    return h.energy >= tune.impact_per_chop;
}

}  // namespace

bool TreeFelling::swung(const Piece& p, const float pos[3], const float rot[4], Swung& f) const {
    // Leaning, not falling: see impact_lean_deg. A log on the ground is
    // on its side, so this never holds one back.
    const float up_y = 1.0f - 2.0f * (rot[0] * rot[0] + rot[2] * rot[2]);
    if (std::acos((std::max)(-1.0f, (std::min)(1.0f, up_y))) * 57.29578f < tune_.impact_lean_deg)
        return false;
    // While it still has its crown the whole TREE is swinging, and the
    // trunk runs on past the bole: a 23 m tree whose bole is 7 m would
    // otherwise sweep nothing past 7 m and never reach what it is
    // falling on. Once shed, the trunk is all there is.
    const TreeShape& fm = shapes_->model(p.model);
    const float reach = p.crowned ? (std::max)(p.hi, fm.top) : p.hi;
    float rx = p.ax_hi[0], rz = p.ax_hi[1], rr = 0.0f;
    if (p.crowned) fm.axis_at(reach, rx, rz, rr);
    model_point(pos, rot, p.scale, p.ax_lo[0], p.lo, p.ax_lo[1], f.a);
    model_point(pos, rot, p.scale, rx, reach, rz, f.b);
    f.crown_r = p.crowned ? fm.crown_r * p.scale : 0.0f;
    if (p.crowned) model_point(pos, rot, p.scale, 0.0f, fm.crown_centre, 0.0f, f.crown_c);
    f.r = p.r;
    f.mass = p.mass;
    return true;
}

// WHAT A BLOW THROWS, paid out of the energy it ADDED, a chop's worth
// at a time (Piece::fx_owed says why). Wood meeting wood throws
// CHIPS at the point it struck -- the axe's own row, flying back
// the way the faller came and up -- and a crown in it throws LEAVES:
// the faller's own where its crown hit, and the struck tree's shaken
// out of ITS crown, which is what a tree being hit does. A crown
// brushing a trunk is twigs more than chips, so it throws a few.
// Counts go as the square root of the chops: a blow ten chops hard
// is a bigger spray than one, not ten of them.
void TreeFelling::impact_fx(Piece& p, float crown_r, uint64_t struck, const Hit& h, float added, const float* shake_c, float shake_r) {
    float& owed = p.fx_owed[struck];
    owed += added;
    if (owed < 0.5f * tune_.impact_per_chop) return;
    const float chops = owed / tune_.impact_per_chop;
    owed = 0.0f;
    const float root = std::sqrt(chops);
    const float back[3] = {-h.n[0], 0.9f, -h.n[2]};
    const int chips = (std::min)(48, int((h.crown ? 4.0f : 12.0f) * root + 0.5f));
    int got = burst("wood_chip", h.onto, back, 0.12f, 1.0f, chips);
    fx_.impact_chips += got;
    const float down[3] = {0.0f, -1.0f, 0.0f};
    const int leaves = (std::min)(64, int(10.0f * root + 0.5f));
    if (h.crown) {
        const int l = burst("leaf", h.at, down, crown_r * 0.6f, 1.0f, leaves);
        fx_.impact_leaves += l;
        got += l;
    }
    if (shake_c) {
        const int l = burst("leaf", shake_c, down, shake_r, 1.0f, leaves);
        fx_.impact_leaves += l;
        got += l;
    }
    if (got > 0) ++fx_.impact_bursts;
}

// ... on whoever stands in its way. One blow a pair, by the same peak-of-the-load rule.
void TreeFelling::hit_bodies(Piece& p, const std::function<bool(const float c[3], const float d[3], float r, Hit&)>& meets) {
    for (const Body& who : bodies_) {
        if (who.height <= 0.1f) continue;
        const float r = (std::max)(who.radius, 0.05f);
        const float foot = (std::min)(r, 0.45f * who.height);
        const float c[3] = {who.feet[0], who.feet[1] + foot, who.feet[2]};
        const float d[3] = {who.feet[0], who.feet[1] + who.height - foot, who.feet[2]};
        Hit h;
        if (!meets(c, d, r, h)) continue;
        float& peak = p.struck[kPlayerKey + uint64_t(who.player)];
        if (h.energy <= peak) continue;
        PlayerHit* ph = nullptr;
        for (size_t i = player_hits_.size(); i-- > 0;)
            if (player_hits_[i].tree == p.tree && player_hits_[i].stage == p.stage && player_hits_[i].player == who.player) {
                ph = &player_hits_[i];
                break;
            }
        if (!ph) {
            if (player_hits_.size() > 32) player_hits_.erase(player_hits_.begin());
            player_hits_.push_back(PlayerHit());
            ph = &player_hits_.back();
            ph->player = who.player;
            ph->tree = p.tree;
            ph->stage = p.stage;
        }
        ph->speed = (std::max)(ph->speed, h.speed);
        ph->mass = (std::max)(ph->mass, h.mass);
        ph->energy = (std::max)(ph->energy, h.energy);
        ph->damage += (h.energy - peak) / tune_.impact_per_chop * tune_.chop_damage;
        peak = h.energy;
    }
}

// Its crown came off because it met the ground, as fast as it was last seen to come down: the
// moment itself may have been lost on the way.
void TreeFelling::crown_down(const LogState& l) {
    const auto it = seen_.find(l.key);
    if (it == seen_.end() || it->second.fell <= 0.0f || !world_) return;
    float at[3];
    model_point(l.pos, l.rot, l.scale, 0.0f, shapes_->model(it->second.p.model).crown_centre, 0.0f, at);
    at[1] = world_->ground_below(at[0], at[2], at[1] + 3.0f);
    landed(it->second.p, at, it->second.fell);
}

// What one that is moved on another machine throws up as it comes down and rolls. There are no
// contacts to go by here: it is on the ground where its bark is seen to be.
void TreeFelling::seen_on_ground(Piece& p, const Falling& g, float& fell) {
    if (!world_ || (!show_.burst && !show_.sound)) return;
    const auto point = [&](float x, float y, float z, float at[3], float v[3]) {
        float was[3];
        model_point(g.now.pos, g.now.rot, p.scale, x, y, z, at);
        model_point(g.pos, g.rot, p.scale, x, y, z, was);
        for (int k = 0; k < 3; ++k) v[k] = (at[k] - was[k]) / g.dt;
        return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    };
    // How fast, as step() has it: its middle, and what its turning adds at its reach.
    const auto fast = [&](float hi, float hx, float hz, float reach) {
        float a[3], b[3], va[3], vb[3], m[3], d[3];
        point(p.ax_lo[0], p.lo, p.ax_lo[1], a, va);
        point(hx, hi, hz, b, vb);
        for (int k = 0; k < 3; ++k) { m[k] = 0.5f * (va[k] + vb[k]); d[k] = vb[k] - va[k]; }
        const float len = (std::max)(0.1f, (hi - p.lo) * p.scale);
        return std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]) + std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) / len * reach;
    };
    if (p.crowned) {                           // pivoting on its stump; crown_down() has its landing
        const float top = (std::max)(shapes_->model(p.model).top, p.hi);
        fell = (std::max)(fell, fast(top, 0.0f, 0.0f, (top - p.lo) * p.scale));
        return;
    }
    const int kAlong = 5;
    const float kTouch = 0.12f;                // the drawn place is only so exact
    const float sp = fast(p.hi, p.ax_hi[0], p.ax_hi[1], p.r);
    // Between two places it was told of, a stop is drawn as a slowing: what it lands with is
    // what it was doing just before.
    fell = (std::max)(sp, fell - 40.0f * g.dt);
    float lin[3] = {0, 0, 0}, on[kAlong][3];
    for (int i = 0; i < kAlong; ++i) {
        const float u = float(i) / float(kAlong - 1);
        float v[3];
        point(p.ax_lo[0] + (p.ax_hi[0] - p.ax_lo[0]) * u, p.lo + (p.hi - p.lo) * u, p.ax_lo[1] + (p.ax_hi[1] - p.ax_lo[1]) * u, on[i], v);
        for (int k = 0; k < 3; ++k) lin[k] += v[k] / float(kAlong);
    }
    if (fell < kRestSpeed) return;
    bool ground = false;
    for (int i = 0; i < kAlong; ++i) {
        const float floor = world_->ground_below(on[i][0], on[i][2], on[i][1] + 1.0f);
        if (on[i][1] - p.r > floor + kTouch) continue;
        ground = true;
        on[i][1] = floor;
        landed(p, on[i], fell);
    }
    roll_frame(p, g.dt, lin, ground);
}

// The bodies are on another machine, so how fast each point goes is how far it was seen to
// go, and what it weighs is what that machine made it of.
void TreeFelling::fall_on(const std::vector<Falling>& all) {
    if (!shapes_) return;
    for (auto& s : seen_) s.second.seen = false;
    for (const Falling& g : all) {
        if (g.now.model >= shapes_->trees.size() || g.dt <= 0.0f) continue;
        SeenFall& s = seen_[g.now.key];
        if (s.gone > 60.0f) s.p.dust_n = 0;        // it had lain still: this is another landing
        s.seen = true;
        s.gone = 0.0f;
        Piece& p = s.p;
        const bool shed = p.crowned && !g.now.crowned;
        if (p.key != g.now.key || shed) {
            p.key = g.now.key;
            p.tree = g.now.tree;
            p.model = g.now.model;
            p.scale = g.now.scale;
            p.stage = g.now.stage;
            p.crowned = g.now.crowned;
            p.lo = g.now.lo;
            p.hi = g.now.hi;
            piece_geometry(p);
            const TreeShape& m = shapes_->model(p.model);
            const float a[3] = {p.ax_lo[0] * p.scale, p.lo * p.scale, p.ax_lo[1] * p.scale};
            const float b[3] = {p.ax_hi[0] * p.scale, p.hi * p.scale, p.ax_hi[1] * p.scale};
            s.heft = p.crowned ? PhysicsWorld::log_heft(p.r, p.lo * p.scale, p.hi * p.scale, (std::max)(m.trunk_top(), p.hi) * p.scale, tune_.crown_mass_share)
                               : PhysicsWorld::piece_heft(p.r, a, b);
        }
        for (int k = 0; k < 3; ++k) p.pos[k] = g.now.pos[k];
        for (int k = 0; k < 4; ++k) p.rot[k] = g.now.rot[k];
        seen_on_ground(p, g, s.fell);
        Swung f;
        if (!swung(p, g.now.pos, g.now.rot, f)) continue;
        auto speed = [&](const float at[3], float v[3]) {
            // The same point of it, then and now.
            float own[3], was[3];
            world_point(g.now.pos, g.now.rot, 1.0f, at, own);
            model_point(g.pos, g.rot, 1.0f, own[0], own[1], own[2], was);
            for (int k = 0; k < 3; ++k) v[k] = (at[k] - was[k]) / g.dt;
            return true;
        };
        const auto meets = [&](const float c[3], const float d[3], float r, Hit& h) {
            return strike(f, tune_, c, d, r, speed, [&](const float at[3], const float n[3], float& m) { m = s.heft.met(g.now.pos, g.now.rot, at, n); return m > 0.0f; }, h);
        };
        hit_bodies(p, meets);
        // And what it throws off the trees and logs in its way, which the host has hurt.
        if (!show_.burst || !world_ || p.stage != 0) continue;
        const auto throws = [&](uint64_t struck, const float c[3], const float d[3], float r, const float* crown, float spread) {
            Hit h;
            if (!meets(c, d, r, h)) return;
            float& peak = p.struck[struck];
            if (h.energy <= peak) return;
            impact_fx(p, f.crown_r, struck, h, h.energy - peak, crown, spread);
            peak = h.energy;
        };
        const float room = p.r + f.crown_r + 0.5f;
        for (const worldgen::TreeInstance& t : world_->tree_field().standing()) {
            const TreeShape& m = shapes_->tree(t);
            const float ts = shapes_->scale(t), pad = room + m.trunk_radius * ts;
            if (t.x < (std::min)(f.a[0], f.b[0]) - pad || t.x > (std::max)(f.a[0], f.b[0]) + pad ||
                t.z < (std::min)(f.a[2], f.b[2]) - pad || t.z > (std::max)(f.a[2], f.b[2]) + pad) continue;
            const float c[3] = {t.x, t.y, t.z}, d[3] = {t.x, t.y + (std::max)(m.crown_base, 0.5f * m.top) * ts, t.z};
            const float crown[3] = {t.x, t.y + m.crown_centre * ts, t.z};
            throws(uint64_t(t.id), c, d, m.trunk_radius * ts, crown, m.crown_r * ts * 0.6f);
        }
        for (const auto& o : pieces_) {
            const Piece& q = o.second;
            // Not itself, nor the log of a tree it has just brought down, nor one on its way too.
            if (q.key == p.key || q.tree == p.tree || q.stage > 1 || q.moving || p.struck.count(uint64_t(q.tree))) continue;
            float c[3], d[3];
            model_point(q.pos, q.rot, q.scale, q.ax_lo[0], q.lo, q.ax_lo[1], c);
            model_point(q.pos, q.rot, q.scale, q.ax_hi[0], q.hi, q.ax_hi[1], d);
            throws(q.key, c, d, q.r, nullptr, 0.0f);
        }
    }
    // What it has already done to them is remembered for as long as it may roll on.
    for (auto it = seen_.begin(); it != seen_.end();) it = !it->second.seen && ++it->second.gone > 1200.0f ? seen_.erase(it) : std::next(it);
}

// A falling trunk against everything else: the trees still standing, and
// the logs already lying about.
//
// ENERGY, not force -- and the energy the blow actually delivers, which is
// two things the first version had wrong. The mass is what the body
// PRESENTS AT THE POINT that touched, along the line the blow pushes
// (`PhysicsWorld::body_impact_mass`), not a flat half of the trunk: a crown
// is a tenth of the tree's mass eight metres off its centre of mass, so it
// meets a few tens of kilogrammes, and the middle of a bole meets the whole
// log. And the speed is the CLOSING speed along that line, so a crown
// sweeping PAST a trunk does nothing, where its full speed counted before.
// Between them they are what the eye reads as "it came down hard on it"
// rather than "it was in the way", and they are why a wood no longer goes
// over like dominoes.
//
// A log on the ground takes the same blow against its own health: enough
// and a whole one breaks in two, enough again and a half comes apart into
// rounds of firewood. It needs no knock -- it is a real body and the
// collision has already shoved it.
//
// One blow per pair, so a log that comes to rest leaning on a trunk does
// not saw it down.
void TreeFelling::impacts_frame() {
    if (pieces_.empty()) return;
    const std::vector<worldgen::TreeInstance>& st = world_->tree_field().standing();
    struct Knock { uint32_t id = 0, by = 0; float away[3] = {0, 0, 0}; };
    std::vector<Knock> knocked;
    struct Hurt { uint64_t key = 0; float damage = 0.0f; };
    std::vector<Hurt> hurt;
    auto hurt_so_far = [&](uint64_t key) {
        float d = 0.0f;
        for (size_t i = 0; i < hurt.size(); ++i) if (hurt[i].key == key) d += hurt[i].damage;
        return d;
    };
    for (std::unordered_map<uint64_t, Piece>::iterator it = pieces_.begin(); it != pieces_.end(); ++it) {
        Piece& p = it->second;
        // A half or a billet carries nothing worth passing on to a TREE --
        // but a round of firewood rolling down a slope is exactly the sort
        // of thing that should catch someone's legs, so every stage is
        // tested against the player. The energy floor is what decides
        // whether it is worth anything: a 111 kg round at 4 m/s is under a
        // kilojoule and does nothing at all.
        bool active = false;
        float pos[3], rot[4];
        if (!physics_->body_pose(p.body, pos, rot, active) || !active) continue;
        float vel[3], spin[3];
        if (!physics_->body_velocity(p.body, vel, spin)) continue;
        const float sp = std::sqrt(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
        const float wl = std::sqrt(spin[0] * spin[0] + spin[1] * spin[1] + spin[2] * spin[2]);
        const float len = (p.hi - p.lo) * p.scale;
        if (sp + wl * len < tune_.impact_min_speed) continue;
        Swung f;
        if (!swung(p, pos, rot, f)) continue;
        const float (&a)[3] = f.a;
        const float (&b)[3] = f.b;
        const float crown_r = f.crown_r;
        auto strike = [&](const float c[3], const float d[3], float target_r, Hit& h) {
            return engine::strike(f, tune_, c, d, target_r, [&](const float at[3], float v[3]) { return physics_->body_point_velocity(p.body, at, v); },
                                  [&](const float at[3], const float n[3], float& m) {
                                      // One that is held has no weight here but what it is made of.
                                      if (p.held == 0) return physics_->body_impact_mass(p.body, at, n, m);
                                      m = p.heft.met(pos, rot, at, n);
                                      return m > 0.0f;
                                  }, h);
        };
        // One entry per pair, added to as the blow grows.
        auto record = [&](uint64_t struck, bool is_piece, int stage, uint32_t tree, const Hit& h,
                          float dmg, bool done) {
            Impact* im = nullptr;
            for (size_t i = impacts_.size(); i-- > 0;)
                if (impacts_[i].faller == p.tree && impacts_[i].struck == struck) {
                    im = &impacts_[i];
                    break;
                }
            if (!im) {
                if (impacts_.size() > 64) impacts_.erase(impacts_.begin());
                impacts_.push_back(Impact());
                im = &impacts_.back();
                im->faller = p.tree;
                im->struck = struck;
                im->piece = is_piece;
                im->stage = stage;
                im->tree = tree;
            }
            im->speed = (std::max)(im->speed, h.speed);
            im->mass = (std::max)(im->mass, h.mass);
            im->energy = (std::max)(im->energy, h.energy);
            im->damage += dmg;
            im->felled = im->felled || (!is_piece && done);
            im->broke = im->broke || (is_piece && done);
        };

        // The trees still standing, and the logs already down: a whole
        // bole only.
        const float lo_x = (std::min)(a[0], b[0]), hi_x = (std::max)(a[0], b[0]);
        const float lo_z = (std::min)(a[2], b[2]), hi_z = (std::max)(a[2], b[2]);
        for (size_t i = 0; p.stage == 0 && i < st.size(); ++i) {
            const worldgen::TreeInstance& t = st[i];
            const TreeShape& m = shapes_->tree(t);
            const float ts = shapes_->scale(t);
            const float tr_r = m.trunk_radius * ts;
            const float pad = p.r + crown_r + tr_r + 0.5f;
            if (t.x < lo_x - pad || t.x > hi_x + pad || t.z < lo_z - pad || t.z > hi_z + pad) continue;
            // The standing trunk, from its base to where its crown begins.
            const float c[3] = {t.x, t.y, t.z};
            const float d[3] = {t.x, t.y + (std::max)(m.crown_base, 0.5f * m.top) * ts, t.z};
            Hit h;
            if (!strike(c, d, tr_r, h)) continue;
            float& peak = p.struck[uint64_t(t.id)];
            if (h.energy <= peak) continue;
            const float dmg = (h.energy - peak) / tune_.impact_per_chop * tune_.chop_damage;
            {
                const float cc[3] = {t.x, t.y + m.crown_centre * ts, t.z};
                impact_fx(p, crown_r, uint64_t(t.id), h, h.energy - peak, cc, m.crown_r * ts * 0.6f);
            }
            peak = h.energy;
            const float health = tree_health(tr_r);
            const float took = hurt_tree(t.id, dmg);
            const bool down = took >= health;
            record(uint64_t(t.id), false, 0, t.id, h, dmg, down);
            if (!down) continue;
            // It goes down the way it was pushed, and the faller carries on
            // with what it has left.
            Knock k;
            k.id = t.id;
            k.by = p.tree;
            const float hl = std::sqrt(h.n[0] * h.n[0] + h.n[2] * h.n[2]);
            if (hl > 1e-3f) { k.away[0] = h.n[0] / hl; k.away[2] = h.n[2] / hl; }
            else { k.away[0] = 1.0f; }
            knocked.push_back(k);
            float lv[3], av[3];
            for (int kk = 0; kk < 3; ++kk) { lv[kk] = vel[kk] * tune_.impact_keep; av[kk] = spin[kk] * tune_.impact_keep; }
            if (p.held == 0) physics_->set_body_velocity(p.body, lv, av);
        }

        // ... and the logs already on the ground. A round of firewood is
        // left out: it is already the thing a log breaks down into, so
        // there is nothing for a blow to do to it but shove it, which the
        // contact has done.
        for (std::unordered_map<uint64_t, Piece>::const_iterator jt = pieces_.begin();
             p.stage == 0 && jt != pieces_.end(); ++jt) {
            const Piece& q = jt->second;
            if (q.key == p.key || q.stage > 1) continue;
            // Not the tree this one has just knocked down. Its log is a new
            // target with a fresh health and a fresh peak, and the faller is
            // still inside it, so the same blow landed again on the next
            // frame and the next: a small tree went from standing to firewood
            // in three hundredths of a second without ever falling.
            if (q.felled_by == uint64_t(p.tree)) continue;
            float c[3], d[3];
            model_point(q.pos, q.rot, q.scale, q.ax_lo[0], q.lo, q.ax_lo[1], c);
            model_point(q.pos, q.rot, q.scale, q.ax_hi[0], q.hi, q.ax_hi[1], d);
            Hit h;
            if (!strike(c, d, q.r, h)) continue;
            float& peak = p.struck[q.key];
            if (h.energy <= peak) continue;
            const float dmg = (h.energy - peak) / tune_.impact_per_chop * tune_.chop_damage;
            impact_fx(p, crown_r, q.key, h, h.energy - peak, nullptr, 0.0f);
            peak = h.energy;
            Hurt hu;
            hu.key = q.key;
            hu.damage = dmg;
            const bool breaks = q.health - hurt_so_far(q.key) - dmg <= 0.0f;
            hurt.push_back(hu);
            record(q.key, true, q.stage, q.tree, h, dmg, breaks);
        }

        // ... and the player, standing in the way. One blow per pair as
        // ever, by the same peak-of-the-load rule: a tree bearing down on
        // them goes on hurting, a log lying on them does not.
        // WHAT THE PLAYER HAS BUILT (ADR-009 decision 12). The fourth
        // target in this loop, and the arithmetic is the other three's
        // exactly: the mass the body met AT the contact, the closing
        // speed there, the graze floor and the peak-load rule, so a tree
        // that brushes a roof costs it nothing and one that comes down on
        // it goes through.
        for (size_t bi = 0; bi < build_targets_.size(); ++bi) {
            const BuildTarget& bt = build_targets_[bi];
            // The capsule the segment test wants: along the longest axis,
            // the next longest as the radius.
            int ax = 0;
            if (bt.h[1] > bt.h[ax]) ax = 1;
            if (bt.h[2] > bt.h[ax]) ax = 2;
            float rr = 0.0f;
            for (int k = 0; k < 3; ++k)
                if (k != ax) rr = (std::max)(rr, bt.h[k]);
            float dir[3] = {0.0f, 0.0f, 0.0f};
            if (ax == 0) { dir[0] = bt.cs; dir[2] = bt.sn; }
            else if (ax == 2) { dir[0] = -bt.sn; dir[2] = bt.cs; }
            else dir[1] = 1.0f;
            float c[3], d2w[3];
            for (int k = 0; k < 3; ++k) {
                c[k] = bt.c[k] - dir[k] * bt.h[ax];
                d2w[k] = bt.c[k] + dir[k] * bt.h[ax];
            }
            Hit h;
            if (!strike(c, d2w, rr, h)) continue;
            // AND THE GATE: the contact has to be in the piece's own box,
            // inflated by the faller's radius. The capsule above is the
            // broad phase and nothing more -- for a 0.12 m wall it is a
            // cylinder a metre thick.
            {
                const float wx = h.at[0] - bt.c[0], wy = h.at[1] - bt.c[1], wz = h.at[2] - bt.c[2];
                const float lx = wx * bt.cs + wz * bt.sn;
                const float lz = -wx * bt.sn + wz * bt.cs;
                if (std::fabs(lx) > bt.h[0] + p.r || std::fabs(wy) > bt.h[1] + p.r ||
                    std::fabs(lz) > bt.h[2] + p.r)
                    continue;
            }
            float& peak = p.struck[kBuildKey + uint64_t(bt.id)];
            if (h.energy <= peak) continue;
            BuildHit* bh = nullptr;
            for (size_t i = build_hits_.size(); i-- > 0;)
                if (build_hits_[i].id == bt.id && build_hits_[i].tree == p.tree &&
                    build_hits_[i].stage == p.stage) {
                    bh = &build_hits_[i];
                    break;
                }
            if (!bh) {
                if (build_hits_.size() > 64) build_hits_.erase(build_hits_.begin());
                build_hits_.push_back(BuildHit());
                bh = &build_hits_.back();
                bh->id = bt.id;
                bh->tree = p.tree;
                bh->stage = p.stage;
            }
            bh->speed = (std::max)(bh->speed, h.speed);
            bh->mass = (std::max)(bh->mass, h.mass);
            bh->energy = (std::max)(bh->energy, h.energy);
            bh->damage += (h.energy - peak) / tune_.impact_per_chop * tune_.chop_damage;
            peak = h.energy;
        }
        hit_bodies(p, [&](const float c[3], const float d[3], float r, Hit& h) { return strike(c, d, r, h); });
    }

    // What the blows did, once nothing is iterating the pieces any more:
    // split() and billet() both rebuild the map.
    for (size_t i = 0; i < hurt.size(); ++i) {
        std::unordered_map<uint64_t, Piece>::iterator q = pieces_.find(hurt[i].key);
        if (q == pieces_.end()) continue;
        q->second.health -= hurt[i].damage;
        if (q->second.health > 0.0f) continue;
        // No hit flash: impacts_frame has no clock, and a log broken by a
        // tree landing on it does not need the axe's.
        if (q->second.stage == 0) split(q->second, -100.0f);
        else billet(q->second, -100.0f);
    }
    for (size_t i = 0; i < knocked.size(); ++i) {
        const std::vector<worldgen::TreeInstance>& now = world_->tree_field().standing();
        for (size_t j = 0; j < now.size(); ++j) {
            if (now[j].id != knocked[i].id) continue;
            const worldgen::TreeInstance t = now[j];
            const float s = shapes_->scale(t);
            float rot[4];
            tree_standing_rotation(t, rot);
            const float base[3] = {t.x, t.y, t.z};
            Piece* log = fell(t.id, t.species * kTreeVariants + (t.variant % kTreeVariants), s, base,
                              rot, knocked[i].away, true);
            if (log) log->felled_by = knocked[i].by;
            break;
        }
    }
}

// What a swing from `eye` along `dir` would meet: the nearest standing trunk
// (`*tree`) or log lying about (`*piece`), within the axe's reach. False if
// neither. chop() acts on it; wood_in_reach() only asks.
bool TreeFelling::target(const float eye[3], const float dir[3], const worldgen::TreeInstance** tree,
                         uint64_t* piece, float* dist) const {
    *tree = nullptr;
    *piece = 0;
    if (!ready()) return false;
    const std::vector<worldgen::TreeInstance>& st = world_->tree_field().standing();

    // Nearest trunk the ray meets within reach: a vertical cylinder per tree,
    // from the ground to where its crown begins.
    float best_t = kReach;
    const worldgen::TreeInstance* best = nullptr;
    uint64_t best_piece = 0;
    const float hx = dir[0], hz = dir[2];
    const float hl2 = hx * hx + hz * hz;
    for (size_t i = 0; i < st.size(); ++i) {
        const worldgen::TreeInstance& t = st[i];
        const float ox = eye[0] - t.x, oz = eye[2] - t.z;
        if (ox * ox + oz * oz > 64.0f) continue;
        const TreeShape& m = shapes_->tree(t);
        const float s = shapes_->scale(t);
        const float r = m.trunk_radius * s * 1.15f;   // a little generous: bark, flare
        if (hl2 < 1e-6f) continue;
        // |o + d t|^2 = r^2 in the plane.
        const float a = hl2, b = 2.0f * (ox * hx + oz * hz), c = ox * ox + oz * oz - r * r;
        const float disc = b * b - 4.0f * a * c;
        if (disc < 0.0f) continue;
        float tt = (-b - std::sqrt(disc)) / (2.0f * a);
        if (tt < 0.0f) tt = 0.0f;   // standing inside the bark counts
        if (tt > best_t) continue;
        const float y = eye[1] + dir[1] * tt - t.y;
        if (y < -0.3f || y > std::fmax(m.crown_base, 0.5f * m.top) * s) continue;
        best_t = tt;
        best = &t;
    }
    // ... and the logs lying about, which are capsules. A round of firewood
    // is not a chop target: E picks it up, and an axe swung at a pile of it
    // should reach the tree behind.
    for (std::unordered_map<uint64_t, Piece>::const_iterator it = pieces_.begin(); it != pieces_.end(); ++it) {
        const Piece& p = it->second;
        if (p.stage >= 2) continue;
        float a[3], b[3];
        model_point(p.pos, p.rot, p.scale, p.ax_lo[0], p.lo, p.ax_lo[1], a);
        model_point(p.pos, p.rot, p.scale, p.ax_hi[0], p.hi, p.ax_hi[1], b);
        const float e2[3] = {eye[0] + dir[0] * kReach, eye[1] + dir[1] * kReach, eye[2] + dir[2] * kReach};
        float u = 0.0f, v = 0.0f;
        const float d2 = seg_seg(eye, e2, a, b, u, v);
        const float hit_r = p.r + 0.25f;    // the axe has a head, not a point
        if (d2 > hit_r * hit_r) continue;
        const float tt = u * kReach;
        if (tt > best_t) continue;
        best_t = tt;
        best = nullptr;
        best_piece = p.key;
    }
    *tree = best;
    *piece = best_piece;
    if (dist) *dist = best_t;
    return best || best_piece;
}

bool TreeFelling::wood_in_reach(const float eye[3], const float dir[3], float& dist) const {
    const worldgen::TreeInstance* t = nullptr;
    uint64_t p = 0;
    return target(eye, dir, &t, &p, &dist);
}

int TreeFelling::species_hardness(int species) const {
    if (!shapes_ || species < 0 || size_t(species) >= shapes_->species.size()) return 1;
    return shapes_->species[size_t(species)].hardness;
}

int TreeFelling::chop(const float eye[3], const float dir[3], float time, float damage, Blow* out, int tier) {
    if (out) *out = Blow();
    if (!ready()) return kChopNothing;
    const worldgen::TreeInstance* best = nullptr;
    uint64_t best_piece = 0;
    target(eye, dir, &best, &best_piece, nullptr);
    if (best) {
        const worldgen::TreeInstance t = *best;   // standing() changes if it falls
        return chop_tree(t, time, damage, out, tier);
    }
    if (!best_piece) return kChopNothing;
    return chop_piece(best_piece, time, damage, out, tier);
}

void TreeFelling::wood_near(const float p[3], float radius, std::vector<WoodShape>& out) const {
    if (!world_ || !shapes_ || shapes_->trees.empty()) return;      // it wants no physics, and a copy has none
    const std::vector<worldgen::TreeInstance>& st = world_->tree_field().standing();
    for (const worldgen::TreeInstance& t : st) {
        const TreeShape& m = shapes_->tree(t);
        const float s = shapes_->scale(t);
        const float r = m.trunk_radius * s * 1.15f;   // a little generous: bark, flare
        const float ox = p[0] - t.x, oz = p[2] - t.z;
        if (ox * ox + oz * oz > (radius + r) * (radius + r)) continue;
        WoodShape w;
        w.key = t.id;
        w.a[0] = t.x; w.a[1] = t.y - 0.3f; w.a[2] = t.z;
        w.b[0] = t.x; w.b[1] = t.y + std::fmax(m.crown_base, 0.5f * m.top) * s; w.b[2] = t.z;
        w.r = r;
        out.push_back(w);
    }
    for (std::unordered_map<uint64_t, Piece>::const_iterator it = pieces_.begin(); it != pieces_.end(); ++it) {
        const Piece& q = it->second;
        if (q.stage >= 2) continue;
        WoodShape w;
        w.piece = true;
        w.key = q.key;
        model_point(q.pos, q.rot, q.scale, q.ax_lo[0], q.lo, q.ax_lo[1], w.a);
        model_point(q.pos, q.rot, q.scale, q.ax_hi[0], q.hi, q.ax_hi[1], w.b);
        w.r = q.r + 0.1f;   // the axe has a head, not a point
        // Near enough: the segment's nearest point to p, within the radius.
        const float ab[3] = {w.b[0] - w.a[0], w.b[1] - w.a[1], w.b[2] - w.a[2]};
        const float ap[3] = {p[0] - w.a[0], p[1] - w.a[1], p[2] - w.a[2]};
        const float l2 = ab[0] * ab[0] + ab[1] * ab[1] + ab[2] * ab[2];
        float u = l2 > 1e-8f ? (ap[0] * ab[0] + ap[1] * ab[1] + ap[2] * ab[2]) / l2 : 0.0f;
        u = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
        const float dx = ap[0] - ab[0] * u, dy = ap[1] - ab[1] * u, dz = ap[2] - ab[2] * u;
        if (dx * dx + dy * dy + dz * dz > (radius + w.r) * (radius + w.r)) continue;
        out.push_back(w);
    }
}

int TreeFelling::chop_wood(const WoodShape& w, float time, float damage, Blow* out, int tier) {
    if (out) *out = Blow();
    if (!ready()) return kChopNothing;
    if (w.piece) return chop_piece(w.key, time, damage, out, tier);
    for (const worldgen::TreeInstance& t : world_->tree_field().standing())
        if (t.id == uint32_t(w.key)) {
            const worldgen::TreeInstance copy = t;   // standing() changes if it falls
            return chop_tree(copy, time, damage, out, tier);
        }
    return kChopNothing;
}

int TreeFelling::too_hard(const WoodShape& w, int tier) const {
    int species = -1;
    if (w.piece) {
        const auto it = pieces_.find(w.key);
        if (it != pieces_.end()) species = int(it->second.model / kTreeVariants);
    } else
        for (const worldgen::TreeInstance& t : world_->tree_field().standing()) if (t.id == uint32_t(w.key)) { species = t.species; break; }
    const int hard = species < 0 ? 0 : species_hardness(species);
    return tier > 0 && hard > tier ? hard : 0;
}

int TreeFelling::chop_tree(const worldgen::TreeInstance& t, float time, float damage, Blow* out, int tier) {
    Blow blow;
    // Harder wood than the axe: it bounces off and takes nothing.
    if (tier > 0 && species_hardness(t.species) > tier) {
        blow.result = kChopTooHard;
        blow.tree = t.id;
        blow.need_tier = species_hardness(t.species);
        if (out) *out = blow;
        return kChopTooHard;
    }
    const TreeShape& m = shapes_->tree(t);
    const float s = shapes_->scale(t);
    const float trunk_r = m.trunk_radius * s;
    const float health = tree_health(trunk_r);
    const float took = hurt_tree(t.id, damage);
    if (show_.shake) show_.shake(t.id, time);
    blow.tree = t.id;
    blow.need = hits_needed(trunk_r);
    blow.hits = (std::min)(blow.need, int(took / (std::max)(0.01f, tune_.chop_damage) + 0.999f));
    if (took < health) {
        blow.result = kChopHit;
        if (out) *out = blow;
        return kChopHit;
    }
    float rot[4];
    tree_standing_rotation(t, rot);
    // Where it goes is the TREE's business, not the axe's: the way it
    // already leans, and a heading of its own from its id if it stands
    // too straight to have one. Being able to aim a fall by walking
    // round the trunk was most of what made it read as a kick.
    float away[3];
    if (!topple_lean(rot, away)) topple_heading(t.id, away);
    const float base[3] = {t.x, t.y, t.z};
    fell(t.id, t.species * kTreeVariants + (t.variant % kTreeVariants), s, base, rot, away, false);
    blow.result = kChopFelled;
    blow.hits = blow.need;
    if (out) *out = blow;
    return kChopFelled;
}

int TreeFelling::chop_piece(uint64_t key, float time, float damage, Blow* out, int tier) {
    Blow blow;
    std::unordered_map<uint64_t, Piece>::iterator pi = pieces_.find(key);
    if (pi == pieces_.end()) return kChopNothing;
    Piece& p = pi->second;
    const int hard = species_hardness(int(p.model / kTreeVariants));
    if (tier > 0 && hard > tier) {
        blow.result = kChopTooHard;
        blow.tree = p.tree;
        blow.piece = true;
        blow.need_tier = hard;
        if (out) *out = blow;
        return kChopTooHard;
    }
    p.health -= damage;
    p.hit_time = time;
    blow.tree = p.tree;
    blow.piece = true;
    blow.stage = p.stage;
    blow.need = (std::max)(1, int(p.max_health / (std::max)(0.01f, tune_.chop_damage) + 0.999f));
    blow.hits = (std::min)(blow.need,
                           int((p.max_health - p.health) / (std::max)(0.01f, tune_.chop_damage) + 0.999f));
    if (p.health > 0.0f) {
        blow.result = kChopHit;
        if (out) *out = blow;
        return kChopHit;
    }
    blow.hits = blow.need;
    if (p.stage == 0) {
        split(p, time);
        blow.result = kChopSplit;
    } else {
        blow.wood = billet(p, time);
        blow.result = kChopBilleted;
    }
    if (out) *out = blow;
    return blow.result;
}

// A whole log, chopped through: two halves, each carrying the motion the
// log had there, so one lying on a slope does not simply sit still.
void TreeFelling::split(Piece& p, float time) {
    release_hinge(p);                // it may still be mid-fall on its stump
    if (p.crowned) bear(p);
    const Piece parent = p;          // copied: pieces_ is about to change
    const float at = parent.lo + (parent.hi - parent.lo) * tune_.split_at;
    float vel[3] = {0, 0, 0}, spin[3] = {0, 0, 0};
    physics_->body_velocity(parent.body, vel, spin);
    physics_->remove_body(parent.body);
    pieces_.erase(parent.key);
    const float bands[2][2] = {{parent.lo, at}, {at, parent.hi}};
    for (int i = 0; i < 2; ++i) {
        // A half is nudged apart a little along the trunk, so the two do not
        // start inside each other and shove.
        const float push = i == 0 ? -0.35f : 0.35f;
        float axis[3];
        const float up[3] = {0.0f, 1.0f, 0.0f};
        qrot(parent.rot, up, axis);
        float v[3];
        for (int k = 0; k < 3; ++k) v[k] = vel[k] + axis[k] * push;
        Piece* q = make_piece(parent, bands[i][0], bands[i][1], 1, parent.pos, parent.rot, v, spin, false);
        if (q) q->hit_time = time;
    }
}

// Half a log, chopped through: rounds of firewood. As many as it takes for
// none to be longer than billet_max_m, never fewer than `billets`. Returns
// the wood they are worth between them.
int TreeFelling::billet(Piece& p, float time) {
    release_hinge(p);
    const Piece parent = p;
    const float len = (parent.hi - parent.lo) * parent.scale;
    const int n = rounds_of(len);
    float vel[3] = {0, 0, 0}, spin[3] = {0, 0, 0};
    physics_->body_velocity(parent.body, vel, spin);
    physics_->remove_body(parent.body);
    pieces_.erase(parent.key);
    int wood = 0;
    for (int i = 0; i < n; ++i) {
        const float lo = parent.lo + (parent.hi - parent.lo) * float(i) / float(n);
        const float hi = parent.lo + (parent.hi - parent.lo) * float(i + 1) / float(n);
        Piece* q = make_piece(parent, lo, hi, 2, parent.pos, parent.rot, vel, spin, false);
        if (!q) continue;
        q->hit_time = time;
        wood += q->wood;
        // The round is now only the SIGHT of the log coming apart: it
        // fades out over kBilletFade and what is left behind is a bundle
        // of wood (ADR-009 decision 12b), the same object every other
        // source of wood leaves. The caller drains `dropped_` and puts
        // them there -- felling knows nothing about items.
        q->fading = true;
        q->fade = 1.0f;
        Dropped g;
        const float mid = 0.5f * (q->lo + q->hi);
        const float ax = 0.5f * (q->ax_lo[0] + q->ax_hi[0]);
        const float az = 0.5f * (q->ax_lo[1] + q->ax_hi[1]);
        model_point(q->pos, q->rot, q->scale, ax, mid, az, g.pos);
        g.wood = q->wood;
        dropped_.push_back(g);
        firewood_burst(*q, g.pos);
    }
    return wood;
}

void TreeFelling::moving(std::vector<std::array<float, 4> >& out) const {
    for (const auto& kv : pieces_) {
        const Piece& p = kv.second;
        bool active = false;
        float pos[3], rot[4];
        if (!physics_->body_pose(p.body, pos, rot, active) || !active) continue;
        const TreeShape& m = shapes_->model(p.model);
        const float top = p.crowned ? (std::max)(p.hi, m.top) : p.hi;
        out.push_back({{pos[0], pos[1], pos[2], (top + (p.crowned ? m.crown_r : 0.0f)) * p.scale + p.r + 0.5f}});
    }
}

bool TreeFelling::aim_wood(const float eye[3], const float dir[3], float reach, Pick& out) const {
    bool found = false;
    float best = reach;
    for (std::unordered_map<uint64_t, Piece>::const_iterator it = pieces_.begin(); it != pieces_.end(); ++it) {
        const Piece& p = it->second;
        if (p.stage < 2 || p.fading) continue;   // a fading round is wood on the ground now
        float a[3], b[3];
        model_point(p.pos, p.rot, p.scale, p.ax_lo[0], p.lo, p.ax_lo[1], a);
        model_point(p.pos, p.rot, p.scale, p.ax_hi[0], p.hi, p.ax_hi[1], b);
        const float e2[3] = {eye[0] + dir[0] * reach, eye[1] + dir[1] * reach, eye[2] + dir[2] * reach};
        float u = 0.0f, v = 0.0f;
        const float d2 = seg_seg(eye, e2, a, b, u, v);
        const float hit_r = p.r + 0.2f;
        if (d2 > hit_r * hit_r) continue;
        const float tt = u * reach;
        if (tt > best) continue;
        best = tt;
        out.key = p.key;
        out.wood = p.wood;
        out.dist = tt;
        found = true;
    }
    return found;
}

int TreeFelling::take_wood(uint64_t key) {
    std::unordered_map<uint64_t, Piece>::iterator it = pieces_.find(key);
    if (it == pieces_.end() || it->second.stage < 2) return 0;
    const int wood = it->second.wood;
    physics_->remove_body(it->second.body);
    pieces_.erase(it);
    return wood;
}

void TreeFelling::shapes(std::vector<Shape>& out) const {
    out.clear();
    for (std::unordered_map<uint32_t, Stump>::const_iterator it = stumps_.begin(); it != stumps_.end(); ++it) {
        const Stump& s = it->second;
        Shape st;
        st.id = s.id;
        st.tree = s.id;
        st.capsule = false;
        st.a[0] = s.base[0]; st.a[1] = s.base[1] - 0.5f; st.a[2] = s.base[2];
        st.b[0] = s.base[0]; st.b[1] = s.base[1] + s.top; st.b[2] = s.base[2];
        st.r = s.r / 0.85f;
        out.push_back(st);
    }
    for (std::unordered_map<uint64_t, Piece>::const_iterator it = pieces_.begin(); it != pieces_.end(); ++it) {
        const Piece& p = it->second;
        // A fading round is gone in under a second: not worth a navmesh
        // rebuild, which is the same call debris is left out of.
        if (p.fading) continue;
        float pos[3], rot[4];
        bool active = false;
        if (!physics_ || told_) {                        // told of by somebody else
            for (int k = 0; k < 3; ++k) pos[k] = p.pos[k];
            for (int k = 0; k < 4; ++k) rot[k] = p.rot[k];
            active = p.moving;
        } else if (!physics_->body_pose(p.body, pos, rot, active)) continue;
        Shape lg;
        lg.id = p.key;
        lg.tree = p.tree;
        lg.capsule = true;
        model_point(pos, rot, p.scale, p.ax_lo[0], p.lo, p.ax_lo[1], lg.a);
        model_point(pos, rot, p.scale, p.ax_hi[0], p.hi, p.ax_hi[1], lg.b);
        lg.r = p.r;
        lg.resting = !active;
        out.push_back(lg);
    }
}

bool TreeFelling::log_pose(uint32_t id, float pos[3], float rot[4], bool& active) const {
    const Piece* best = nullptr;
    for (std::unordered_map<uint64_t, Piece>::const_iterator it = pieces_.begin(); it != pieces_.end(); ++it) {
        if (it->second.tree != id) continue;
        if (!best || it->second.key < best->key) best = &it->second;
    }
    if (!best) return false;
    return physics_->body_pose(best->body, pos, rot, active);
}

bool TreeFelling::piece_state(uint32_t id, int& stage, float& health, float& max_health) const {
    const Piece* best = nullptr;
    for (std::unordered_map<uint64_t, Piece>::const_iterator it = pieces_.begin(); it != pieces_.end(); ++it) {
        if (it->second.tree != id) continue;
        if (!best || it->second.key < best->key) best = &it->second;
    }
    if (!best) return false;
    stage = best->stage;
    health = best->health;
    max_health = best->max_health;
    return true;
}

bool TreeFelling::roll_piece(uint32_t id, float speed) {
    Piece* best = nullptr;
    for (std::unordered_map<uint64_t, Piece>::iterator it = pieces_.begin(); it != pieces_.end(); ++it) {
        if ((id && it->second.tree != id) || it->second.fading || !it->second.body) continue;
        if (!best || it->second.key < best->key) best = &it->second;
    }
    if (!best || !best->body) return false;
    bool active = false;
    physics_->body_pose(best->body, best->pos, best->rot, active);
    // Its length in the world, flattened; the roll is square to it, and a
    // body rolling without slipping on level ground spins at v / r about
    // up x v.
    float a[3], b[3];
    model_point(best->pos, best->rot, best->scale, best->ax_lo[0], best->lo, best->ax_lo[1], a);
    model_point(best->pos, best->rot, best->scale, best->ax_hi[0], best->hi, best->ax_hi[1], b);
    float ax = b[0] - a[0], az = b[2] - a[2];
    const float al = std::sqrt(ax * ax + az * az);
    if (al < 1e-3f) return false;
    ax /= al; az /= al;
    const float v[3] = {-az * speed, 0.0f, ax * speed};
    const float w = speed / (std::max)(best->r, 0.05f);
    // up x v = (vz, 0, -vx), normalised and scaled.
    const float spin[3] = {ax * w, 0.0f, az * w};
    physics_->set_body_velocity(best->body, v, spin);
    return true;
}

bool TreeFelling::piece_motion(uint32_t id, float& lin, float& ang) const {
    const Piece* best = nullptr;
    for (std::unordered_map<uint64_t, Piece>::const_iterator it = pieces_.begin(); it != pieces_.end(); ++it) {
        if (it->second.tree != id) continue;
        if (!best || it->second.key < best->key) best = &it->second;
    }
    if (!best) return false;
    float v[3] = {0, 0, 0}, w[3] = {0, 0, 0};
    if (!physics_->body_velocity(best->body, v, w)) return false;
    lin = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    ang = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
    return true;
}

bool TreeFelling::tree_damage(uint32_t id, float& taken, float& health) const {
    float base[3], h = 0.0f, r = 0.0f;
    int hits = 0;
    if (!tree_info(id, base, h, r, hits)) return false;
    std::unordered_map<uint32_t, float>::const_iterator it = damage_.find(id);
    taken = it == damage_.end() ? 0.0f : it->second;
    health = tree_health(r);
    return true;
}

bool TreeFelling::tree_info(uint32_t id, float base[3], float& height, float& trunk_r, int& hits) const {
    const std::vector<worldgen::TreeInstance>& st = world_->tree_field().standing();
    for (size_t i = 0; i < st.size(); ++i) {
        if (st[i].id != id) continue;
        const TreeShape& m = shapes_->tree(st[i]);
        const float s = shapes_->scale(st[i]);
        base[0] = st[i].x; base[1] = st[i].y; base[2] = st[i].z;
        height = st[i].height;
        trunk_r = m.trunk_radius * s;
        hits = hits_needed(trunk_r);
        return true;
    }
    return false;
}

// What follows from which tree it was and where: its width, its top, the lie of
// the ground under it, and a body where there is anything to walk into it.
void TreeFelling::stump_body(Stump& s) const {
    const TreeShape& m = shapes_->model(s.model);
    s.r = m.trunk_radius * s.scale * 0.85f;
    s.top = kCutHeight * s.scale;
    if (!no_flare_bend()) world_->tree_field().ground_slope(s.id, s.base[0], s.base[2], s.slope);
    if (!physics_) return;
    const float a[3] = {s.base[0], s.base[1] - 0.4f, s.base[2]};
    const float b[3] = {s.base[0], s.base[1] + s.top - s.r, s.base[2]};
    s.body = physics_->add_static_capsule(a, b, s.r);
}

// --- as another machine is told of it -------------------------------------------

bool TreeFelling::tree_state(uint32_t id, TreeState& out) const {
    out = TreeState();
    out.id = id;
    out.felled = world_ && world_->tree_field().is_felled(id);
    const auto d = damage_.find(id);
    if (d != damage_.end()) out.damage = d->second;
    const auto s = stumps_.find(id);
    if (s != stumps_.end()) {
        out.stump = true;
        out.model = s->second.model;
        out.scale = s->second.scale;
        for (int k = 0; k < 3; ++k) out.base[k] = s->second.base[k];
        for (int k = 0; k < 4; ++k) out.rot[k] = s->second.rot[k];
    }
    return out.felled || out.stump || d != damage_.end();
}

void TreeFelling::put_tree(const TreeState& t) {
    if (!world_ || !shapes_ || (t.stump && t.model >= shapes_->trees.size())) return;
    touched_.note(t.id);
    world_->tree_field().set_felled(t.id, t.felled);
    const auto had = damage_.find(t.id);
    if (!t.felled && t.damage > (had == damage_.end() ? 0.0f : had->second) + 1.0e-3f && hurt_.size() < 256) hurt_.push_back(t.id);
    if (t.damage > 0.0f) damage_[t.id] = t.damage; else damage_.erase(t.id);
    const auto was = stumps_.find(t.id);
    if (was != stumps_.end()) {
        if (was->second.body) physics_->remove_body(was->second.body);
        stumps_.erase(was);
    }
    if (!t.stump) return;
    Stump s;
    s.id = t.id;
    s.model = t.model;
    s.scale = t.scale;
    for (int k = 0; k < 3; ++k) s.base[k] = t.base[k];
    for (int k = 0; k < 4; ++k) s.rot[k] = t.rot[k];
    stump_body(s);
    stumps_[s.id] = s;
}

void TreeFelling::touched_trees(std::vector<uint64_t>& ids) const {
    if (world_) for (uint32_t id : world_->tree_field().all_felled()) ids.push_back(id);
    for (const auto& d : damage_) if (!world_ || !world_->tree_field().is_felled(d.first)) ids.push_back(d.first);
}

void TreeFelling::logs(std::vector<uint64_t>& keys) const {
    for (const auto& p : pieces_) if (!p.second.fading) keys.push_back(p.first);
}

void TreeFelling::lie(Piece& p, bool active) const {
    if (p.held != 0) { p.moving = true; return; }
    float d2 = 0.0f, r2 = 0.0f;
    for (int k = 0; k < 3; ++k) d2 += (p.pos[k] - p.lay_pos[k]) * (p.pos[k] - p.lay_pos[k]);
    for (int k = 0; k < 4; ++k) r2 += (p.rot[k] - p.lay_rot[k]) * (p.rot[k] - p.lay_rot[k]);
    // Half the angle between them is about the length of their difference.
    const bool stirred = std::sqrt(d2) + 2.0f * std::sqrt(r2) * p.hi * p.scale > kStirred;
    if (active) { p.moving = p.moving || stirred; return; }
    // Told of as on its way, it is told where it ended, if that is back where it began.
    if (stirred || p.moving)
        for (int k = 0; k < 4; ++k) { p.lay_rot[k] = p.rot[k]; if (k < 3) p.lay_pos[k] = p.pos[k]; }
    p.moving = false;
}

bool TreeFelling::log_state(uint64_t key, LogState& out) const {
    const auto it = pieces_.find(key);
    if (it == pieces_.end() || it->second.fading) return false;
    const Piece& p = it->second;
    out.key = key;
    out.tree = p.tree;
    out.model = p.model;
    out.scale = p.scale;
    out.stage = p.stage;
    out.crowned = p.crowned;
    out.moving = p.moving;
    out.held = p.held;
    out.lo = p.lo;
    out.hi = p.hi;
    out.health = p.health;
    for (int k = 0; k < 3; ++k) out.pos[k] = p.moving ? p.pos[k] : p.lay_pos[k];
    for (int k = 0; k < 4; ++k) out.rot[k] = p.moving ? p.rot[k] : p.lay_rot[k];
    return true;
}

// With no body: whoever tells of it says where it is, and nothing here may move it but
// server/logs.h, whose body it keeps for as long as it is the same piece of wood.
void TreeFelling::put_log(const LogState& s) {
    if (!shapes_ || s.model >= shapes_->trees.size()) return;
    const auto had = pieces_.find(s.key);
    if (had != pieces_.end() && had->second.body && had->second.stage == s.stage && had->second.crowned == s.crowned && had->second.model == s.model &&
        had->second.lo == s.lo && had->second.hi == s.hi && had->second.scale == s.scale) {
        Piece& p = had->second;
        p.moving = s.moving;
        p.held = s.held;
        p.health = s.health;
        for (int k = 0; k < 3; ++k) p.lay_pos[k] = s.pos[k];
        for (int k = 0; k < 4; ++k) p.lay_rot[k] = s.rot[k];
        return;
    }
    take_log(s.key);
    Piece p;
    p.key = s.key;
    p.tree = s.tree;
    p.model = s.model;
    p.scale = s.scale;
    p.stage = s.stage;
    p.crowned = s.crowned;
    p.moving = s.moving;
    p.held = s.held;
    p.lo = s.lo;
    p.hi = s.hi;
    for (int k = 0; k < 3; ++k) p.pos[k] = p.lay_pos[k] = s.pos[k];
    for (int k = 0; k < 4; ++k) p.rot[k] = p.lay_rot[k] = s.rot[k];
    piece_geometry(p);
    p.health = s.health;
    next_piece_ = (std::max)(next_piece_, s.key);
    pieces_[s.key] = p;
}

void TreeFelling::take_log(uint64_t key) {
    const auto it = pieces_.find(key);
    if (it == pieces_.end()) return;
    if (it->second.body) { release_hinge(it->second); physics_->remove_body(it->second.body); }
    pieces_.erase(it);
}

// --- whose it is to move ----------------------------------------------------------

void TreeFelling::middle(const Piece& p, const float pos[3], const float rot[4], float out[3]) const {
    model_point(pos, rot, p.scale, 0.5f * (p.ax_lo[0] + p.ax_hi[0]), 0.5f * (p.lo + p.hi), 0.5f * (p.ax_lo[1] + p.ax_hi[1]), out);
}

void TreeFelling::weigh(Piece& p) const {
    const float a[3] = {p.ax_lo[0] * p.scale, p.lo * p.scale, p.ax_lo[1] * p.scale};
    const float b[3] = {p.ax_hi[0] * p.scale, p.hi * p.scale, p.ax_hi[1] * p.scale};
    p.heft = PhysicsWorld::piece_heft(p.r, a, b);
}

bool TreeFelling::solid(uint64_t key, Solid& out) const {
    const auto it = pieces_.find(key);
    if (it == pieces_.end() || it->second.fading || it->second.crowned || it->second.stage > 1) return false;
    const Piece& p = it->second;
    out.body = p.body;
    out.held = p.held;
    for (int k = 0; k < 3; ++k) out.pos[k] = p.pos[k];
    for (int k = 0; k < 4; ++k) out.rot[k] = p.rot[k];
    model_point(p.pos, p.rot, p.scale, p.ax_lo[0], p.lo, p.ax_lo[1], out.a);
    model_point(p.pos, p.rot, p.scale, p.ax_hi[0], p.hi, p.ax_hi[1], out.b);
    out.r = p.r;
    out.mass = p.mass;
    return true;
}

void TreeFelling::hold(uint64_t key, int player) {
    const auto it = pieces_.find(key);
    if (it == pieces_.end() || it->second.held == player) return;
    Piece& p = it->second;
    p.held = player;
    p.moving = true;                             // till it has come to rest here
    p.slow_s = 0.0f;
    if (player != 0) weigh(p);
    if (physics_ && p.body) physics_->set_led(p.body, player != 0);
}

void TreeFelling::embody(uint64_t key, bool on) {
    const auto it = pieces_.find(key);
    if (!physics_ || it == pieces_.end() || (it->second.body != 0) == on) return;
    Piece& p = it->second;
    if (!on) {
        physics_->remove_body(p.body);
        p.body = 0;
        p.ease_k = 0.0f;
        return;
    }
    const float a[3] = {p.ax_lo[0] * p.scale, p.lo * p.scale, p.ax_lo[1] * p.scale};
    const float b[3] = {p.ax_hi[0] * p.scale, p.hi * p.scale, p.ax_hi[1] * p.scale};
    const float none[3] = {0.0f, 0.0f, 0.0f};
    p.body = physics_->add_piece(p.pos, p.rot, p.r, a, b, none, none, true);
    if (!p.body) return;
    physics_->watch_contacts(p.body, true);
    physics_->set_led(p.body, true);
}

void TreeFelling::lead(uint64_t key, const float pos[3], const float rot[4], float dt) {
    const auto it = pieces_.find(key);
    if (it == pieces_.end()) return;
    Piece& p = it->second;
    if (physics_ && p.body) physics_->move_kinematic(p.body, pos, rot, dt);
    if (told_ || dt <= 0.0f) is_at(key, pos, rot);          // else step() reads where it has got to
}

void TreeFelling::is_at(uint64_t key, const float pos[3], const float rot[4]) {
    const auto it = pieces_.find(key);
    if (it == pieces_.end()) return;
    for (int k = 0; k < 3; ++k) it->second.pos[k] = pos[k];
    for (int k = 0; k < 4; ++k) it->second.rot[k] = rot[k];
}

void TreeFelling::set_led(uint64_t key, bool on) {
    const auto it = pieces_.find(key);
    if (physics_ && it != pieces_.end() && it->second.body) physics_->set_led(it->second.body, on);
}

void TreeFelling::put_there(uint64_t key, const float pos[3], const float rot[4], const float vel[3], const float spin[3]) {
    const auto it = pieces_.find(key);
    if (it == pieces_.end()) return;
    Piece& p = it->second;
    for (int k = 0; k < 3; ++k) p.pos[k] = pos[k];
    for (int k = 0; k < 4; ++k) p.rot[k] = rot[k];
    if (!physics_ || !p.body) return;
    physics_->put_body(p.body, pos, rot, vel, spin);
}

void TreeFelling::ease(uint64_t key, const float pos[3], const float rot[4]) {
    const auto it = pieces_.find(key);
    if (it == pieces_.end()) return;
    Piece& p = it->second;
    float was[3], is[3], d2 = 0.0f;
    middle(p, pos, rot, was);
    middle(p, p.pos, p.rot, is);
    for (int k = 0; k < 3; ++k) { p.ease_off[k] = was[k] - is[k]; d2 += p.ease_off[k] * p.ease_off[k]; }
    p.ease_k = d2 > kEaseMost * kEaseMost ? 0.0f : 1.0f;
    const float back[4] = {-p.rot[0], -p.rot[1], -p.rot[2], p.rot[3]};
    qmul(rot, back, p.ease_rot);
    if (p.ease_rot[3] < 0.0f) for (float& q : p.ease_rot) q = -q;
}

void TreeFelling::eased(const Piece& p, float pos[3], float rot[4]) const {
    if (p.ease_k <= 0.0f) return;
    float mid[3], q[4], to[4], l2 = 0.0f;
    middle(p, pos, rot, mid);
    for (int k = 0; k < 4; ++k) { q[k] = p.ease_rot[k] * p.ease_k + (k == 3 ? 1.0f - p.ease_k : 0.0f); l2 += q[k] * q[k]; }
    for (float& c : q) c /= std::sqrt(l2);
    qmul(q, rot, to);
    const float none[3] = {0.0f, 0.0f, 0.0f};
    float out[3];
    middle(p, none, to, out);
    for (int k = 0; k < 3; ++k) pos[k] = mid[k] + p.ease_off[k] * p.ease_k - out[k];
    for (int k = 0; k < 4; ++k) rot[k] = to[k];
}

bool TreeFelling::drawn(uint64_t key, float pos[3], float rot[4]) const {
    const auto it = pieces_.find(key);
    if (it == pieces_.end() || !it->second.body || !physics_ || !physics_->body_drawn(it->second.body, pos, rot)) return false;
    eased(it->second, pos, rot);
    return true;
}

void TreeFelling::run_ease(float dt) {
    const float by = std::exp(-dt / kEaseTau);
    for (auto& p : pieces_)
        if (p.second.ease_k > 0.0f && (p.second.ease_k *= by) < 0.002f) p.second.ease_k = 0.0f;
}

bool TreeFelling::save(const char* path, uint32_t field_id, std::string& error) const {
    FILE* f = std::fopen(path, "wb");
    if (!f) { error = std::string("could not open ") + path; return false; }
    const uint32_t ns = static_cast<uint32_t>(stumps_.size());
    const uint32_t np = static_cast<uint32_t>(pieces_.size());
    std::fwrite(&kMagic, 4, 1, f);
    std::fwrite(&kFormat, 4, 1, f);
    std::fwrite(&field_id, 4, 1, f);
    std::fwrite(&ns, 4, 1, f);
    std::fwrite(&np, 4, 1, f);
    for (std::unordered_map<uint32_t, Stump>::const_iterator it = stumps_.begin(); it != stumps_.end(); ++it) {
        const Stump& s = it->second;
        std::fwrite(&s.id, 4, 1, f);
        std::fwrite(&s.model, 4, 1, f);
        std::fwrite(&s.scale, 4, 1, f);
        std::fwrite(s.base, 4, 3, f);
        std::fwrite(s.rot, 4, 4, f);
    }
    for (std::unordered_map<uint64_t, Piece>::const_iterator it = pieces_.begin(); it != pieces_.end(); ++it) {
        const Piece& p = it->second;
        const int32_t stage = p.stage;
        std::fwrite(&p.tree, 4, 1, f);
        std::fwrite(&p.model, 4, 1, f);
        std::fwrite(&p.scale, 4, 1, f);
        std::fwrite(&stage, 4, 1, f);
        std::fwrite(&p.lo, 4, 1, f);
        std::fwrite(&p.hi, 4, 1, f);
        std::fwrite(&p.health, 4, 1, f);
        std::fwrite(p.pos, 4, 3, f);
        std::fwrite(p.rot, 4, 4, f);
    }
    std::fclose(f);
    return true;
}

bool TreeFelling::load(const char* path, uint32_t field_id, std::string& error, bool& mismatch) {
    mismatch = false;
    if (!ready()) { error = "no trees to measure the logs by"; return false; }
    FILE* f = std::fopen(path, "rb");
    if (!f) { error = std::string("could not open ") + path; return false; }
    uint32_t magic = 0, fmt = 0, fid = 0, ns = 0, np = 0;
    if (std::fread(&magic, 4, 1, f) != 1 || std::fread(&fmt, 4, 1, f) != 1 ||
        std::fread(&fid, 4, 1, f) != 1 || std::fread(&ns, 4, 1, f) != 1 ||
        magic != kMagic || fmt != kFormat) {
        std::fclose(f);
        error = std::string("not a tree save: ") + path;
        return false;
    }
    if (std::fread(&np, 4, 1, f) != 1) { std::fclose(f); error = "truncated tree save"; return false; }
    if (fid != field_id) {
        // A different world: its tree ids name other trees.
        std::fclose(f);
        mismatch = true;
        error = "tree save is for a different world";
        return false;
    }
    for (uint32_t i = 0; i < ns; ++i) {
        Stump s;
        if (std::fread(&s.id, 4, 1, f) != 1 || std::fread(&s.model, 4, 1, f) != 1 ||
            std::fread(&s.scale, 4, 1, f) != 1 || std::fread(s.base, 4, 3, f) != 3 ||
            std::fread(s.rot, 4, 4, f) != 4) {
            std::fclose(f);
            error = "truncated tree save";
            return false;
        }
        if (stumps_.count(s.id)) continue;
        if (s.model >= shapes_->trees.size()) { std::fclose(f); error = "a stump of no known tree"; return false; }
        world_->tree_field().set_felled(s.id, true);
        damage_.erase(s.id);
        touched_.note(s.id);
        std::unordered_map<uint32_t, uint32_t>::iterator c = colliders_.find(s.id);
        if (c != colliders_.end()) { physics_->remove_body(c->second); colliders_.erase(c); }
        stump_body(s);
        stumps_[s.id] = s;
    }
    for (uint32_t i = 0; i < np; ++i) {
        Piece seed;
        int32_t stage = 0;
        float lo = 0.0f, hi = 0.0f, health = 0.0f, pos[3], rot[4];
        if (std::fread(&seed.tree, 4, 1, f) != 1 || std::fread(&seed.model, 4, 1, f) != 1 ||
            std::fread(&seed.scale, 4, 1, f) != 1 || std::fread(&stage, 4, 1, f) != 1 ||
            std::fread(&lo, 4, 1, f) != 1 || std::fread(&hi, 4, 1, f) != 1 ||
            std::fread(&health, 4, 1, f) != 1 || std::fread(pos, 4, 3, f) != 3 ||
            std::fread(rot, 4, 4, f) != 4) {
            std::fclose(f);
            error = "truncated tree save";
            return false;
        }
        if (seed.model >= shapes_->trees.size()) { std::fclose(f); error = "a log of no known tree"; return false; }
        const float none[3] = {0, 0, 0};
        // Asleep where it came to rest; the first touch wakes it. Its crown
        // went when it fell, whenever that was.
        Piece* p = make_piece(seed, lo, hi, stage < 0 ? 0 : (stage > 2 ? 2 : stage), pos, rot,
                              none, none, true);
        if (p && health > 0.0f) p->health = (std::min)(p->max_health, health);
    }
    std::fclose(f);
    return true;
}

}  // namespace engine
