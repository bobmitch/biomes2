#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/build/raft.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

namespace engine {
namespace build {

namespace {

const float kPi = 3.14159265358979f;

void qmul(const float a[4], const float b[4], float o[4]) {
    o[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
    o[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
    o[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
    o[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
}

void qrot(const float q[4], const float v[3], float o[3]) {
    const float t[3] = {2.0f * (q[1] * v[2] - q[2] * v[1]), 2.0f * (q[2] * v[0] - q[0] * v[2]),
                        2.0f * (q[0] * v[1] - q[1] * v[0])};
    o[0] = v[0] + q[3] * t[0] + (q[1] * t[2] - q[2] * t[1]);
    o[1] = v[1] + q[3] * t[1] + (q[2] * t[0] - q[0] * t[2]);
    o[2] = v[2] + q[3] * t[2] + (q[0] * t[1] - q[1] * t[0]);
}

float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }

// A step of a damped spring towards `target`: semi-implicit, so a 1/60 s
// substep is stable for any frequency the data can sensibly ask for.
void spring(float& x, float& v, float target, float hz, float zeta, float dt) {
    const float w = 2.0f * kPi * hz;
    v += (w * w * (target - x) - 2.0f * zeta * w * v) * dt;
    x += v * dt;
}

// The hull's eight bottom points, in model x and z: the corners, the
// middles of the sides, the bow and the stern.
const int kHullPts = 13;
void hull_points(float hw, float hl, float p[kHullPts][2]) {
    const float pts[kHullPts][2] = {{-hw, -hl}, {hw, -hl}, {-hw, hl}, {hw, hl},
                                    {-hw, 0.0f}, {hw, 0.0f}, {0.0f, hl}, {0.0f, -hl},
                                    {0.0f, 0.0f}, {-0.5f * hw, 0.5f * hl}, {0.5f * hw, 0.5f * hl},
                                    {-0.5f * hw, -0.5f * hl}, {0.5f * hw, -0.5f * hl}};
    std::memcpy(p, pts, sizeof pts);
}

// THE HULL'S BOTTOM POINTS AND HOW DEEP EACH IS (x, z, depth under the
// waterline): a raft's are its box's, all at its draft; a ship's follow its
// LINES -- drawn in to the waterline's breadth towards the ends, where the
// plan closes, and as deep as the keel is there -- so a pointed bow does not
// run aground on water its box's corner would have been over.
void vessel_points(const PieceDef& d, float p[kHullPts][3]) {
    float q[kHullPts][2];
    hull_points(0.5f * d.w, 0.5f * d.h, q);
    for (int i = 0; i < kHullPts; ++i) {
        p[i][0] = q[i][0];
        p[i][1] = q[i][1];
        p[i][2] = d.vessel.draft_m;
    }
    if (d.vessel.form != VesselForm::Holkas) return;
    const HolkasLines H(d.w, d.h);
    for (int i = 0; i < kHullPts; ++i) {
        const float u = q[i][0] / (0.5f * d.w), vz = q[i][1] / (0.5f * d.h);
        const float s = 0.97f * vz;
        const float t_wl = H.keel(s) / (H.keel(s) + H.sheer(s));
        p[i][0] = u * H.half_breadth(s) * H.shape(s, t_wl);
        p[i][1] = H.z_of(s);
        // A point off the centreline is up the bilge, shallower than the keel.
        const float tx = std::fabs(u) * t_wl;
        p[i][2] = H.keel(s) * (1.0f - tx / (std::max)(t_wl, 1e-3f) * 0.6f);
    }
}

}  // namespace

uint32_t Rafts::add(int type, const float pos[3], float yaw) {
    if (!table_ || !table_->valid(type)) return 0;
    const PieceDef& d = (*table_)[type];
    if (!d.is_vessel()) return 0;
    Raft r;
    r.id = next_id_++;
    r.type = d.vessel_base >= 0 ? d.vessel_base : type;
    for (int k = 0; k < 3; ++k) r.pos[k] = pos[k];
    r.yaw = yaw;
    r.health = d.health;
    r.water_y = pos[1];
    r.lay[0] = pos[0]; r.lay[1] = pos[2]; r.lay[2] = yaw;
    rafts_.push_back(r);
    return r.id;
}

void Rafts::drop(uint32_t id) {
    Raft* r = find(id);
    if (!r || def(*r).vessel.drop_m <= 0.0f) return;
    r->pos[1] += def(*r).vessel.drop_m + def(*r).vessel.draft_m;
    r->vy = 0.0f;
    // Not quite level, so one end and one side go in first and she rocks.
    r->pitch = 0.06f;
    r->roll = (id & 1u) ? 0.045f : -0.045f;
    r->dropping = true;
    r->launched = r->wet = 0.0f;
}

bool Rafts::remove(uint32_t id) {
    for (size_t i = 0; i < rafts_.size(); ++i)
        if (rafts_[i].id == id) {
            rafts_.erase(rafts_.begin() + std::ptrdiff_t(i));
            if (aboard_ == id) aboard_ = 0;
            return true;
        }
    return false;
}

void Rafts::clear() {
    rafts_.clear();
    aboard_ = 0;
    rams_.clear();
    plunges_.clear();
    thrown_.clear();
    sunk_.clear();
}

Raft* Rafts::find(uint32_t id) {
    for (Raft& r : rafts_)
        if (r.id == id) return &r;
    return nullptr;
}
const Raft* Rafts::find(uint32_t id) const {
    for (const Raft& r : rafts_)
        if (r.id == id) return &r;
    return nullptr;
}

int Rafts::hull_type(const Raft& r) const {
    const PieceDef& d = def(r);
    return d.hull_type >= 0 ? d.hull_type : r.type;
}

int Rafts::rig_type(const Raft& r) const {
    const PieceDef& d = def(r);
    const int f = std::max(0, std::min(PieceDef::kRigFills - 1,
                                       int(std::floor(r.fill * float(PieceDef::kRigFills - 1) + 0.5f))));
    return d.rig_types[r.sail()][f];
}

void Rafts::rig_pose(const Raft& r, float pos[3], float rot[4]) const {
    const float mast[3] = {0.0f, 0.0f, def(r).vessel.mast_z};
    to_world(r, mast, pos);
    float q[4];
    rotation(r, q);
    const float qb[4] = {0.0f, std::sin(0.5f * r.brace), 0.0f, std::cos(0.5f * r.brace)};
    qmul(q, qb, rot);
}

void Rafts::board(uint32_t id) {
    Raft* r = find(id);
    if (!r || r->sinking) return;
    if (aboard_ != id) leave();
    aboard_ = id;
    own(id);
    r->ladder = 0;
    r->tiller = 0.0f;
    if (!copy_) r->helm = me_;
}

void Rafts::leave() {
    Raft* r = find(aboard_);
    aboard_ = 0;
    if (r && !copy_ && r->helm == me_) r->helm = 0;
}

// --- with others -------------------------------------------------------------------

bool Rafts::take_helm(uint32_t id, int player) {
    Raft* r = find(id);
    if (!r || r->sinking || player <= 0 || (r->helm != 0 && r->helm != player)) return false;
    if (r->helm == player) return true;
    let_go(player);
    r->helm = player;
    r->ladder = 0;
    r->tiller = 0.0f;
    r->shoves.clear();
    if (player != me_) {
        float at[3];
        place(*r, at);
        put_at(id, at, 0, false);        // she stands till they have said where she goes
    }
    return true;
}

void Rafts::release(uint32_t id, int player, const float at[3], const float vel[2], int ladder) {
    Raft* r = find(id);
    if (!r || r->helm != player) return;
    put_at(id, at, ladder, false);
    own(id);
    r->vel[0] = vel[0];
    r->vel[1] = vel[1];
    r->yaw_rate = 0.0f;
    r->helm = 0;
}

void Rafts::let_go(int player) {
    for (Raft& r : rafts_) {
        if (r.helm != player || player == 0) continue;
        if (r.id == aboard_) aboard_ = 0;
        own(r.id);
        r.helm = 0;
    }
}

const Raft* Rafts::steered_by(int player) const {
    for (const Raft& r : rafts_)
        if (player != 0 && !r.sinking && (r.helm == player || (player == me_ && r.id == aboard_))) return &r;
    return nullptr;
}

void Rafts::put_at(uint32_t id, const float at[3], int ladder, bool cut, float dt) {
    Raft* r = find(id);
    if (!r) return;
    const float* v = r->told && !r->fresh ? r->seen_v : r->vel;
    const bool went = r->told && !cut && !r->fresh && dt > 0.0f;
    r->fresh = false;
    // Where she would be by now, going on as she was: she does not stand for a frame.
    const float is[3] = {r->pos[0] + v[0] * dt, r->pos[2] + v[1] * dt, r->yaw + r->yaw_rate * dt};
    if (!r->told) {
        for (int k = 0; k < 3; ++k) r->owed[k] = at[k] - is[k];
        r->owed[2] = std::remainder(r->owed[2], 2.0f * kPi);
        for (float& v : r->paid) v = 0.0f;
        r->told = true;
    }
    // No hull changes her way so fast. While word of her is late she would stop dead under
    // whoever is on her deck, and a game that stood still for a moment says afterwards that
    // she went all of it in one: what is past that is owed, as above.
    if (went) {
        const float to[2] = {at[0] - r->told_at[0], at[1] - r->told_at[1]};
        float d[2] = {to[0] / dt - r->told_v[0], to[1] / dt - r->told_v[1]};
        const float much = std::hypot(d[0], d[1]), most = 20.0f * dt, part = much > most ? most / much : 1.0f;
        for (int k = 0; k < 2; ++k) {
            r->told_v[k] += d[k] * part;
            r->owed[k] += to[k] - r->told_v[k] * dt;
        }
    } else for (int k = 0; k < 2; ++k) r->told_v[k] = v[k];
    if (cut || std::hypot(r->owed[0], r->owed[1]) > 12.0f) {
        for (int k = 0; k < 3; ++k) r->owed[k] = r->paid[k] = 0.0f;
        r->pos[0] = at[0]; r->pos[2] = at[1]; r->yaw = at[2];
        r->vel[0] = r->vel[1] = r->yaw_rate = 0.0f;
        r->told_v[0] = r->told_v[1] = r->seen_v[0] = r->seen_v[1] = 0.0f;
    }
    for (int k = 0; k < 3; ++k) r->told_at[k] = at[k];
    r->ladder = (std::max)(kLadderMin, (std::min)(kLadderMax, ladder));
}

void Rafts::own(uint32_t id) {
    Raft* r = find(id);
    if (!r || !r->told) return;
    float at[3];
    place(*r, at);
    r->told = false;
    r->owed[0] = at[0] - r->pos[0];
    r->owed[1] = at[1] - r->pos[2];
    r->owed[2] = std::remainder(at[2] - r->yaw, 2.0f * kPi);
    for (float& v : r->paid) v = 0.0f;
}

void Rafts::shove(uint32_t id, int player, const float force[2], float secs) {
    Raft* r = find(id);
    if (!r || r->sinking || r->helm != 0) return;
    Raft::Shove s;
    s.player = player;
    s.f[0] = force[0];
    s.f[1] = force[1];
    s.left = secs;
    for (Raft::Shove& o : r->shoves) if (o.player == player) { o = s; return; }
    if (r->shoves.size() < 8) r->shoves.push_back(s);
}

bool Rafts::put(const Raft& as) {
    if (!table_ || as.id == 0 || !table_->valid(as.type) || !(*table_)[as.type].is_vessel() ||
        ((*table_)[as.type].vessel_base >= 0 && (*table_)[as.type].vessel_base != as.type)) return false;
    Raft* r = find(as.id);
    if (r && r->type != as.type) { remove(as.id); r = nullptr; }
    if (!r) {
        Raft n;
        n.id = as.id;
        n.type = as.type;
        n.pos[0] = as.lay[0]; n.pos[1] = as.pos[1]; n.pos[2] = as.lay[1];
        n.yaw = as.lay[2];
        n.water_y = as.pos[1];
        n.ladder = as.lay_ladder;
        n.told = n.fresh = true;
        for (int k = 0; k < 3; ++k) n.told_at[k] = as.lay[k];
        rafts_.push_back(n);
        if (as.launching()) drop(as.id);
        r = &rafts_.back();
        if (as.id >= next_id_) next_id_ = as.id + 1;
    }
    r->health = as.health;
    r->helm = as.helm;
    if (as.sinking && !r->sinking) r->sink_t = as.sink_t;
    r->sinking = as.sinking;
    r->moving = as.moving;
    for (int k = 0; k < 3; ++k) r->lay[k] = as.lay[k];
    r->lay_ladder = as.lay_ladder;
    return true;
}

void Rafts::to_local(const Raft& r, const float w[3], float m[3]) const {
    float q[4];
    rotation(r, q);
    const float qi[4] = {-q[0], -q[1], -q[2], q[3]};
    const float rel[3] = {w[0] - r.pos[0], w[1] - r.pos[1], w[2] - r.pos[2]};
    qrot(qi, rel, m);
}

bool Rafts::over_deck(const Raft& r, const float m[3], float side, float over) const {
    float lo[3], hi[3];
    hull_box(r, lo, hi);
    return m[0] > lo[0] - side && m[0] < hi[0] + side && m[2] > lo[2] - side && m[2] < hi[2] + side && m[1] > lo[1] - 0.3f && m[1] < hi[1] + over;
}

bool Rafts::deck(uint32_t id, const float m[3], float w[3], float* yaw) const {
    const Raft* r = find(id);
    if (!r || !over_deck(*r, m, 1.5f, 6.0f)) return false;
    to_world(*r, m, w);
    if (yaw) *yaw = r->yaw;
    return true;
}

// What she is owed, brought to her; and one that is told of, to where she is said to be.
void Rafts::bring(Raft& r, float dt) {
    // A critically damped spring to nothing, solved over the step.
    const float w = 2.0f, k = std::exp(-w * dt);
    const float was[3] = {r.pos[0], r.pos[2], r.yaw};
    float give[3];
    for (int i = 0; i < 3; ++i) {
        const float o = r.owed[i], b = r.paid[i] + w * o;
        float left = (o + b * dt) * k;
        r.paid[i] = (r.paid[i] - w * b * dt) * k;
        if (std::fabs(left) < 1.0e-3f && std::fabs(r.paid[i]) < 3.0e-3f) left = r.paid[i] = 0.0f;
        give[i] = o - left;
        r.owed[i] = left;
    }
    if (!r.told) {
        r.pos[0] += give[0]; r.pos[2] += give[1]; r.yaw += give[2];
        return;
    }
    r.pos[0] = r.told_at[0] - r.owed[0];
    r.pos[2] = r.told_at[1] - r.owed[1];
    r.yaw = was[2] + std::remainder(r.told_at[2] - r.owed[2] - was[2], 2.0f * kPi);
    // How fast she goes is seen, not said: her wake and her bow want it.
    const float e = 1.0f - std::exp(-dt / 0.1f);
    r.seen_v[0] = (r.pos[0] - was[0]) / dt;
    r.seen_v[1] = (r.pos[2] - was[1]) / dt;
    for (int k = 0; k < 2; ++k) r.vel[k] += (r.seen_v[k] - r.vel[k]) * e;
    r.yaw_rate += ((r.yaw - was[2]) / dt - r.yaw_rate) * e;
    if (r.ram_cd > 0.0f) r.ram_cd -= dt;
}

// Whether she is on her way, and where she lies when she is not.
void Rafts::rests(Raft& r, float dt) {
    float at[3];
    place(r, at);
    const bool still = r.helm == 0 && !r.told && std::hypot(r.vel[0], r.vel[1]) < 0.02f && std::fabs(r.yaw_rate) < 0.004f &&
                       r.owed[0] == 0.0f && r.owed[1] == 0.0f && r.owed[2] == 0.0f && r.shoves.empty();
    if (still && !r.moving && std::hypot(at[0] - r.lay[0], at[1] - r.lay[1]) < 0.01f && std::fabs(std::remainder(at[2] - r.lay[2], 2.0f * kPi)) < 0.002f) {
        r.lay_ladder = r.ladder;
        return;
    }
    r.quiet = still ? r.quiet + dt : 0.0f;
    r.moving = r.quiet < 0.25f;
    if (r.moving) return;
    // Laid to rest: what little way she had is off her.
    r.quiet = 0.0f;
    r.vel[0] = r.vel[1] = r.yaw_rate = 0.0f;
    for (int k = 0; k < 3; ++k) r.lay[k] = at[k];
    r.lay_ladder = r.ladder;
}

void Rafts::push(uint32_t id, const float force[2]) {
    Raft* r = find(id);
    if (!r || r->sinking) return;
    r->push[0] += force[0];
    r->push[1] += force[1];
}

void Rafts::load(uint32_t id, const float p[3], float kg) {
    Raft* r = find(id);
    if (!r || r->sinking || kg <= 0.0f) return;
    const float sy = std::sin(r->yaw), cy = std::cos(r->yaw);
    const float dx = p[0] - r->pos[0], dz = p[2] - r->pos[2];
    // Model +x is (cos, -sin) and +z (sin, cos): the world offset into them.
    const float mx = dx * cy - dz * sy, mz = dx * sy + dz * cy;
    const float tot = r->load_kg + kg;
    r->load_at[0] = (r->load_at[0] * r->load_kg + mx * kg) / tot;
    r->load_at[1] = (r->load_at[1] * r->load_kg + mz * kg) / tot;
    r->load_kg = tot;
}

float Rafts::kick(uint32_t id, const float p[3], float impulse) {
    Raft* r = find(id);
    if (!r || r->sinking || impulse <= 0.0f) return 0.0f;
    const PieceDef& d = def(*r);
    const VesselDef& V = d.vessel;
    const float sy = std::sin(r->yaw), cy = std::cos(r->yaw);
    const float dx = p[0] - r->pos[0], dz = p[2] - r->pos[2];
    const float mx = dx * cy - dz * sy, mz = dx * sy + dz * cy;
    // The hull as a slab (its mass with the water it drags along): its
    // moments about the model's x (pitch) and z (roll).
    const float t = d.thickness;
    const float Ip = V.mass_kg * (d.h * d.h + t * t) / 12.0f;
    const float Ir = V.mass_kg * (d.w * d.w + t * t) / 12.0f;
    const float dvy = impulse / V.mass_kg;
    r->vy -= dvy;
    // A weight forward puts the bow down, which is a POSITIVE pitch (bow up
    // is negative, step_one); a weight on +x puts that side down, a
    // NEGATIVE roll (roll is + with +x higher).
    r->pitch_rate += impulse * mz / Ip;
    r->roll_rate -= impulse * mx / Ir;
    return dvy;
}

void Rafts::steer(float tiller) {
    Raft* r = find(aboard_);
    if (r) r->tiller = clampf(tiller, -1.0f, 1.0f);
}

void Rafts::step_ladder(int by) {
    Raft* r = find(aboard_);
    if (r) r->ladder = std::max(kLadderMin, std::min(kLadderMax, r->ladder + by));
}

bool Rafts::damage(uint32_t id, float dmg) {
    Raft* r = find(id);
    if (!r || r->sinking || dmg <= 0.0f || copy_) return false;
    r->health -= dmg;
    if (r->health > 0.0f) return false;
    r->health = 0.0f;
    r->sinking = true;
    r->sink_t = 0.0f;
    if (aboard_ == id) {
        aboard_ = 0;
        thrown_.push_back(id);
    }
    // Whoever steers her from elsewhere is told she sinks; from here she goes down where she is.
    own(id);
    r->helm = 0;
    r->shoves.clear();
    return true;
}

void Rafts::rotation(const Raft& r, float q[4]) const {
    const float qy[4] = {0.0f, std::sin(0.5f * r.yaw), 0.0f, std::cos(0.5f * r.yaw)};
    const float qp[4] = {std::sin(0.5f * r.pitch), 0.0f, 0.0f, std::cos(0.5f * r.pitch)};
    const float qr[4] = {0.0f, 0.0f, std::sin(0.5f * r.roll), std::cos(0.5f * r.roll)};
    float t[4];
    qmul(qy, qp, t);
    qmul(t, qr, q);
}

void Rafts::to_world(const Raft& r, const float m[3], float w[3]) const {
    float q[4], o[3];
    rotation(r, q);
    qrot(q, m, o);
    for (int k = 0; k < 3; ++k) w[k] = r.pos[k] + o[k];
}

void Rafts::seat(const Raft& r, float out[3]) const { to_world(r, def(r).vessel.seat, out); }

void Rafts::hull_box(const Raft& r, float lo[3], float hi[3]) const {
    const PieceDef& d = def(r);
    lo[0] = -0.5f * d.w; hi[0] = 0.5f * d.w;
    lo[1] = -d.vessel.draft_m - 0.04f; hi[1] = 0.5f * d.thickness + 0.12f;
    lo[2] = -0.5f * d.h; hi[2] = 0.5f * d.h;
    // A SHIP's is its hull's envelope, keel to sheer amidships and post to
    // post: what a ray boards and a body is near. It is not what is stood on
    // (PieceDef::vessel_boxes is).
    if (d.vessel.form == VesselForm::Holkas) {
        const HolkasLines H(d.w, d.h);
        hi[1] = H.freeboard;
        lo[2] = H.z_stern; hi[2] = H.z_bow;
    }
}

uint32_t Rafts::ray(const float o[3], const float d[3], float maxd, float& t_out) const {
    uint32_t best = 0;
    float bt = maxd;
    for (const Raft& r : rafts_) {
        if (r.sinking) continue;
        float q[4];
        rotation(r, q);
        const float qi[4] = {-q[0], -q[1], -q[2], q[3]};
        const float rel[3] = {o[0] - r.pos[0], o[1] - r.pos[1], o[2] - r.pos[2]};
        float lo3[3], ld[3];
        qrot(qi, rel, lo3);
        qrot(qi, d, ld);
        float lo[3], hi[3];
        hull_box(r, lo, hi);
        float t0 = 0.0f, t1 = bt;
        bool hit = true;
        for (int k = 0; k < 3 && hit; ++k) {
            if (std::fabs(ld[k]) < 1e-8f) {
                if (lo3[k] < lo[k] || lo3[k] > hi[k]) hit = false;
                continue;
            }
            float a = (lo[k] - lo3[k]) / ld[k], b = (hi[k] - lo3[k]) / ld[k];
            if (a > b) std::swap(a, b);
            t0 = std::max(t0, a);
            t1 = std::min(t1, b);
            if (t0 > t1) hit = false;
        }
        if (hit && t0 < bt) { bt = t0; best = r.id; }
    }
    t_out = bt;
    return best;
}

float Rafts::hull_distance(const Raft& r, const float p[3]) const {
    float q[4];
    rotation(r, q);
    const float qi[4] = {-q[0], -q[1], -q[2], q[3]};
    const float rel[3] = {p[0] - r.pos[0], p[1] - r.pos[1], p[2] - r.pos[2]};
    float l[3];
    qrot(qi, rel, l);
    float lo[3], hi[3];
    hull_box(r, lo, hi);
    float s = 0.0f;
    for (int k = 0; k < 3; ++k) {
        const float e = l[k] < lo[k] ? lo[k] - l[k] : (l[k] > hi[k] ? l[k] - hi[k] : 0.0f);
        s += e * e;
    }
    return std::sqrt(s);
}

bool Rafts::in_hold(const float p[3]) const {
    for (const Raft& r : rafts_) {
        if (r.sinking) continue;
        const PieceDef& d = def(r);
        if (d.vessel.form != VesselForm::Holkas) continue;
        const float dx = p[0] - r.pos[0], dz = p[2] - r.pos[2];
        const float reach = 0.5f * d.h + 1.0f;
        if (dx * dx + dz * dz > reach * reach) continue;
        float q[4];
        rotation(r, q);
        const float qi[4] = {-q[0], -q[1], -q[2], q[3]};
        const float rel[3] = {dx, p[1] - r.pos[1], dz};
        float m[3];
        qrot(qi, rel, m);
        const HolkasLines H(d.w, d.h);
        if (m[2] <= H.z_stern || m[2] >= H.z_bow) continue;
        const float s = H.s_of(m[2]);
        // Up to kHoldOverRail over her rail (water.hlsl's in_hull keeps the
        // sea's drawing out of the same volume): a crest running past her
        // does not wet a body on her deck.
        const float kHoldOverRail = 2.0f;
        if (m[1] < -H.keel(s) || m[1] > H.sheer(s) + kHoldOverRail) continue;
        if (std::fabs(m[0]) < H.inner_half_breadth(m[2], (std::min)(m[1], H.sheer(s)))) return true;
    }
    return false;
}

bool Rafts::step_off_point(const Raft& r, float out[3]) const {
    if (!ground_ || !solid_) return false;
    const PieceDef& d = def(r);
    const float reach = d.vessel.leave_m;
    const float rad = 0.5f * std::sqrt(d.w * d.w + d.h * d.h);
    const float water = r.water_y;
    float best = 1e30f;
    bool found = false;
    for (int ring = 0; ring < 5; ++ring) {
        const float dist = 0.5f * d.w + 0.4f + (reach + rad - 0.5f * d.w) * float(ring) / 4.0f;
        for (int b = 0; b < 24; ++b) {
            const float a = 2.0f * kPi * float(b) / 24.0f;
            const float x = r.pos[0] + std::sin(a) * dist, z = r.pos[2] + std::cos(a) * dist;
            const float rel[3] = {x - r.pos[0], r.pos[1], z - r.pos[2]};
            (void)rel;
            // Within `leave_m` of the HULL, not of the middle.
            const float p[3] = {x, r.pos[1], z};
            if (hull_distance(r, p) > reach) continue;
            const float gy = ground_(x, z, water + 3.0f);
            // DRY: over the water there now AND over the beach's run-up.
            const float wet = std::max(water_(x, z), dry_level_);
            if (gy < wet + 0.1f || gy > water + 2.5f) continue;   // wet, or a cliff
            if (solid_(x, gy + 0.6f, z) || solid_(x, gy + 1.5f, z)) continue;   // no room to stand
            const float dx = x - r.pos[0], dz = z - r.pos[2];
            const float score = dx * dx + dz * dz;
            if (score < best) {
                best = score;
                out[0] = x; out[1] = gy; out[2] = z;
                found = true;
            }
        }
        if (found) return true;
    }
    return found;
}

int Rafts::count_aground(const Raft& r, float water_mid) const {
    const PieceDef& d = def(r);
    float pts[kHullPts][3];
    vessel_points(d, pts);
    const float sy = std::sin(r.yaw), cy = std::cos(r.yaw);
    int n = 0;
    for (int i = 0; i < kHullPts; ++i) {
        const float wx = r.pos[0] + pts[i][0] * cy + pts[i][1] * sy;
        const float wz = r.pos[2] - pts[i][0] * sy + pts[i][1] * cy;
        if (solid_(wx, water_mid - pts[i][2] + 0.02f, wz)) ++n;
    }
    return n;
}

void Rafts::step(float dt) {
    if (!ready() || dt <= 0.0f) return;
    plunges_.clear();
    stepped += double(dt);
    for (Raft& r : rafts_) {
        bring(r, dt);
        for (size_t i = 0; i < r.shoves.size();) {
            Raft::Shove& s = r.shoves[i];
            const float part = (std::min)(1.0f, s.left / dt);
            r.push[0] += s.f[0] * part;
            r.push[1] += s.f[1] * part;
            if ((s.left -= dt) <= 0.0f) r.shoves.erase(r.shoves.begin() + std::ptrdiff_t(i)); else ++i;
        }
    }
    int sub = int(std::ceil(dt * 60.0f));
    if (sub < 1) sub = 1;
    if (sub > 8) sub = 8;
    const float h = dt / float(sub);
    for (int s = 0; s < sub; ++s)
        for (size_t i = 0; i < rafts_.size(); ++i) step_one(rafts_[i], h);
    for (Raft& r : rafts_) {
        r.push[0] = r.push[1] = 0.0f;
        r.load_kg = 0.0f;
        if (!copy_) rests(r, dt);
    }
    if (copy_) return;                   // that one is gone is the host's to say
    // What has gone under for good.
    for (size_t i = 0; i < rafts_.size();) {
        const Raft& r = rafts_[i];
        if (r.sinking && r.sink_t >= def(r).vessel.sink_s) {
            Sunk k;
            k.id = r.id;
            for (int c = 0; c < 3; ++c) k.pos[c] = r.pos[c];
            sunk_.push_back(k);
            if (aboard_ == r.id) aboard_ = 0;
            rafts_.erase(rafts_.begin() + std::ptrdiff_t(i));
        } else {
            ++i;
        }
    }
}

// The wave-making drag along the bow (VesselDef::wave_drag): nothing to
// speak of under hull speed, a wall past it.
float Rafts::s_wind_lo = 0.5f;
float Rafts::s_wind_hi = 24.0f;

// THE SPEED MAP (VesselDef): full sail's speed on her best point of sail by
// the wind's share of the weather's range, times the point of sail's share
// and the sail level's.
float Rafts::sail_target(const VesselDef& V, float wind, float from_deg, float share) {
    if (share <= 0.0f) return 0.0f;
    // Off the bow EITHER way: 270 degrees round is 90 off the other side. The
    // gauge asks all the way round, and unfolded, everything past 180 ran off
    // the end of the curve below -- its port side read slow, then dead.
    float b = std::fmod(std::fabs(from_deg), 360.0f);
    if (b > 180.0f) b = 360.0f - b;
    if (b < V.no_go_deg) return 0.0f;
    const float span = (std::max)(0.1f, s_wind_hi - s_wind_lo);
    const float g = std::pow(clampf((wind - s_wind_lo) / span, 0.0f, 1.0f), V.wind_curve);
    const float best = V.sail_min_speed + (V.sail_max_speed - V.sail_min_speed) * g;
    // The point of sail: rising from the floor at the no-go zone's edge to the
    // best (a quarter cosine, so it leaves the edge briskly), then easing to
    // run_share of the way up from the floor dead before the wind.
    float bump;
    if (b <= V.best_deg) {
        const float u = (V.best_deg - b) / (V.best_deg - V.no_go_deg);
        const float c = std::cos(0.5f * kPi * u);
        bump = c * c;
    } else {
        const float u = (b - V.best_deg) / (180.0f - V.best_deg);
        bump = 1.0f - (1.0f - V.run_share) * u * u;
    }
    const float point = V.sail_floor + (1.0f - V.sail_floor) * bump;
    return best * point * (V.share_floor + (1.0f - V.share_floor) * clampf(share, 0.0f, 1.0f));
}

float Rafts::resistance(const VesselDef& V, float v) {
    return V.drag_fwd * v * std::fabs(v) + V.drag_lin * v + wave_drag(V, v);
}

float Rafts::wave_drag(const VesselDef& V, float v) {
    const float u = std::fabs(v) / (std::max)(V.hull_speed, 0.1f);
    const float u2 = u * u, u4 = u2 * u2;
    return (v < 0.0f ? -1.0f : 1.0f) * V.wave_drag * u4 * u4;
}

void Rafts::step_one(Raft& r, float dt) {
    const PieceDef& d = def(r);
    const VesselDef& V = d.vessel;
    const bool manned = aboard_ == r.id && !r.sinking;
    const float hw = 0.5f * d.w, hl = 0.5f * d.h;
    const float sy = std::sin(r.yaw), cy = std::cos(r.yaw);
    const float fwd[2] = {sy, cy};     // model +z
    // Model +x, which is the PORT side: the view is right-handed, and the
    // raft's right as the camera behind it sees it is model -x. Only the
    // names below say "starboard" for +x; the arithmetic does not care.
    const float right[2] = {cy, -sy};

    // --- THE WATER: five points, a plane fitted, springs towards it ------
    // ... less what of the wakes she does not ride (VesselDef::wake_ride).
    const float ride_off = wake_ && V.wake_ride < 1.0f ? 1.0f - V.wake_ride : 0.0f;
    auto water_ = [&](float x, float z) {
        return this->water_(x, z) - (ride_off > 0.0f ? ride_off * wake_(x, z) : 0.0f);
    };
    {
        const float mid = water_(r.pos[0], r.pos[2]);
        // Fore and aft at the hull's own ends: a ship's are her waterline's,
        // inside her posts -- sampled at her box's ends, past them, her trim
        // read the crest of her own stern wave and held her tail up.
        float hf = hl, ha = hl;
        if (V.form == VesselForm::Holkas) {
            const HolkasLines L(d.w, d.h);
            hf = 0.8f * L.z_bow;
            ha = -0.8f * L.z_stern;
        }
        const float bow = water_(r.pos[0] + fwd[0] * hf, r.pos[2] + fwd[1] * hf);
        const float stern = water_(r.pos[0] - fwd[0] * ha, r.pos[2] - fwd[1] * ha);
        const float stbd = water_(r.pos[0] + right[0] * hw, r.pos[2] + right[1] * hw);
        const float port = water_(r.pos[0] - right[0] * hw, r.pos[2] - right[1] * hw);
        float heave = (2.0f * mid + bow + stern + stbd + port) / 6.0f;
        r.water_y = heave;
        const float tmax = V.max_tilt_deg * kPi / 180.0f;
        // Bow up is a NEGATIVE angle about the model's x (y' = -z sin a).
        float pitch_t = -std::atan2(bow - stern, hf + ha);
        float roll_t = std::atan2(stbd - port, d.w);
        // SOMEONE ON THE DECK (load): the hull floats lower by their mass
        // over the waterplane, and leans by its moment over the waterplane's
        // second moment -- metacentric, small: an 80 kg player at the rail
        // of a 2 m raft is about 2 degrees.
        if (r.load_kg > 0.0f) {
            const float A = d.w * d.h;
            heave -= r.load_kg / (1000.0f * A);
            pitch_t += r.load_kg * r.load_at[1] / (1000.0f * d.w * d.h * d.h * d.h / 12.0f);
            roll_t -= r.load_kg * r.load_at[0] / (1000.0f * d.h * d.w * d.w * d.w / 12.0f);
        }
        if (r.sinking) {
            const float k = clampf(r.sink_t / V.sink_s, 0.0f, 1.0f);
            heave -= 1.8f * k * k;
            pitch_t += 0.25f * k;   // going down by the bow
            roll_t += 0.15f * k;
        }
        const float keel = r.pos[1] - V.draft_m;
        if (r.dropping && keel <= heave) {
            r.dropping = false;
            r.launched = 0.0f;
            plunges_.push_back({r.id, -r.vy});
        }
        if (r.dropping) {
            r.vy -= 9.81f * dt;
            r.pos[1] += r.vy * dt;
        } else {
            // Just launched she bobs: little damped at first, as ever after kLively seconds.
            const float kLively = 4.0f, calm = clampf(r.launched / kLively, 0.0f, 1.0f);
            if (r.launched < kLively) {
                r.wet = (std::max)(r.wet, clampf((heave - keel) / V.draft_m, 0.0f, 1.0f));
                r.launched += dt;
            } else r.wet = 1.0f;
            spring(r.pos[1], r.vy, heave, V.heave_hz, 0.3f + 0.5f * calm, dt);
            spring(r.pitch, r.pitch_rate, clampf(pitch_t, -tmax, tmax), V.tilt_hz, 0.2f + 0.5f * calm, dt);
            spring(r.roll, r.roll_rate, clampf(roll_t, -tmax, tmax), V.tilt_hz, 0.2f + 0.5f * calm, dt);
        }
        // THE CLAMP IS WHAT "IT NEVER CAPSIZES" IS: whatever the springs
        // overshoot by, the tilt is held inside the limit.
        if (std::fabs(r.pitch) > tmax) { r.pitch = clampf(r.pitch, -tmax, tmax); r.pitch_rate = 0.0f; }
        if (std::fabs(r.roll) > tmax) { r.roll = clampf(r.roll, -tmax, tmax); r.roll_rate = 0.0f; }
    }
    if (r.sinking) {
        r.sink_t += dt;
        if (r.told) return;
        const float k = std::exp(-dt / 0.6f);
        r.vel[0] *= k; r.vel[1] *= k; r.yaw_rate *= k;
        r.pos[0] += r.vel[0] * dt;
        r.pos[2] += r.vel[1] * dt;
        return;
    }

    // --- THE FORCES ------------------------------------------------------
    const float vf = r.vel[0] * fwd[0] + r.vel[1] * fwd[1];
    float F[2] = {0.0f, 0.0f};
    r.drive = 0.0f;
    // The wind at the raft, whoever is aboard: the rig is trimmed to it
    // (and an empty raft's sail still fills, though she is held).
    float w[2];
    wind_(r.pos[0], r.pos[2], w);
    r.wind[0] = w[0]; r.wind[1] = w[1];
    {
        // Trimmed to the TRUE wind while the sail is set, as the speed map is:
        // a ship designed to make 5.8 m/s in 1.5 m/s of air has her apparent
        // wind dead ahead on every point of sail, and trimmed to that her yard
        // was braced hard over and her sail hung slack while it drove her.
        const bool rel = manned && V.sail_levels[r.sail()] <= 0.0f;
        const float app[2] = {w[0] - (rel ? r.vel[0] : 0.0f), w[1] - (rel ? r.vel[1] : 0.0f)};
        const float A = std::sqrt(app[0] * app[0] + app[1] * app[1]);
        const float share = V.sail_levels[r.sail()];
        float brace_t = 0.0f, fill_t = 0.0f;
        if (A > 1e-3f) {
            // The wind off the bow, 0 ahead to 180 astern, and the
            // side it comes over: starboard is model -x, so a wind FROM the
            // starboard side is one moving towards +x (right[]).
            const float c = clampf(-(app[0] * fwd[0] + app[1] * fwd[1]) / A, -1.0f, 1.0f);
            const float beta = std::acos(c) * 180.0f / kPi;
            const bool from_starboard = app[0] * right[0] + app[1] * right[1] > 0.0f;
            float delta, cn;
            const float drive = sail_trim(V, beta, delta, cn);
            // THE SAIL DRIVES HER TO THE SPEED MAP's speed for the TRUE wind
            // at her and its angle off the bow: the push is what her own
            // resistance asks at that speed, so she reaches it at the pace her
            // mass and that resistance allow.
            if (manned && share > 0.0f) {
                const float W = std::sqrt(w[0] * w[0] + w[1] * w[1]);
                const float from = W > 1e-3f ? std::acos(clampf(-(w[0] * fwd[0] + w[1] * fwd[1]) / W, -1.0f, 1.0f)) * 180.0f / kPi
                                             : 0.0f;
                const float vt = sail_target(V, W, from, share);
                if (vt > 0.0f) {
                    const float push = resistance(V, vt);
                    r.drive = push;
                    F[0] += fwd[0] * push; F[1] += fwd[1] * push;
                }
            }
            // THE YARD BRACED ROUND: square across running, turned towards
            // the centreline as the wind comes forward, the windward
            // yardarm going forward -- a turn of (90 - delta) about the
            // mast, + with the wind from starboard (raft.h).
            if (share > 0.0f) {
                brace_t = (90.0f - delta) * kPi / 180.0f * (from_starboard ? 1.0f : -1.0f);
                // How full: the push on the cloth against what fills it taut.
                fill_t = drive > 0.0f ? clampf(std::sqrt(cn / V.drag_flat) * A / V.fill_wind, 0.0f, 1.0f) : 0.0f;
            }
        }
        r.brace += (brace_t - r.brace) * (1.0f - std::exp(-dt / V.brace_tau));
        r.fill += (fill_t - r.fill) * (1.0f - std::exp(-dt / 0.6f));
        // Windage, along the bow when she is piloted and the sail is not
        // driving her: paddling, stopped, or in the no-go zone. (Under sail it
        // is in the speed map.)
        if (manned && !r.told && r.drive <= 0.0f) {
            const float a2[2] = {w[0] - r.vel[0], w[1] - r.vel[1]};
            const float along = (a2[0] * fwd[0] + a2[1] * fwd[1]) * V.windage * std::sqrt(a2[0] * a2[0] + a2[1] * a2[1]);
            F[0] += fwd[0] * along; F[1] += fwd[1] * along;
        }
    }
    if (r.told) return;                  // where she goes is another machine's to say
    if (manned) {
        // THE RUDDER SCULLED, with the sail stowed.
        // The oars make their speed, as the sail does: they push with her
        // resistance there.
        if (r.ladder == 1) {
            const float p = resistance(V, V.paddle_speed);
            F[0] += fwd[0] * p; F[1] += fwd[1] * p;
        }
        if (r.ladder == -1) {
            const float p = resistance(V, V.paddle_back_speed);
            F[0] -= fwd[0] * p; F[1] -= fwd[1] * p;
        }
    } else {
        // AN EMPTY RAFT HOLDS ITS PLACE (decision 18): no wind moves it,
        // and what way it had -- a shove's -- dies away over moored_tau_s.
        const float k = std::exp(-dt / V.moored_tau_s);
        r.vel[0] *= k; r.vel[1] *= k;
        r.yaw_rate *= k;
    }
    // A SHOVE, easing off as she reaches push_speed along it.
    {
        const float pl = std::sqrt(r.push[0] * r.push[0] + r.push[1] * r.push[1]);
        if (pl > 1e-3f) {
            const float d[2] = {r.push[0] / pl, r.push[1] / pl};
            const float along = r.vel[0] * d[0] + r.vel[1] * d[1];
            const float k = clampf(1.0f - along / V.push_speed, 0.0f, 1.0f);
            F[0] += r.push[0] * k;
            F[1] += r.push[1] * k;
        }
    }
    // Drag, quadratic and a little linear, much heavier abeam.
    {
        const float vs = r.vel[0] * right[0] + r.vel[1] * right[1];
        const float df = V.drag_fwd * vf * std::fabs(vf) + V.drag_lin * vf + wave_drag(V, vf);
        const float ds = V.drag_side * vs * std::fabs(vs) + 4.0f * V.drag_lin * vs;
        F[0] -= fwd[0] * df + right[0] * ds;
        F[1] -= fwd[1] * df + right[1] * ds;
    }
    r.vel[0] += F[0] / V.mass_kg * dt;
    r.vel[1] += F[1] / V.mass_kg * dt;
    // GROUNDED IT RUBS: friction for the share of the hull aground, never
    // more than stops it.
    if (r.contacts > 0) {
        const float sp = std::sqrt(r.vel[0] * r.vel[0] + r.vel[1] * r.vel[1]);
        if (sp > 1e-5f) {
            const float dv = (std::min)(sp, V.ground_friction * 9.81f * float(r.contacts) / float(kHullPts) * dt);
            r.vel[0] -= r.vel[0] / sp * dv;
            r.vel[1] -= r.vel[1] / sp * dv;
        }
    }
    {
        const float sp = std::sqrt(r.vel[0] * r.vel[0] + r.vel[1] * r.vel[1]);
        if (sp > V.max_speed) { r.vel[0] *= V.max_speed / sp; r.vel[1] *= V.max_speed / sp; }
    }
    // --- THE TILLER: the turn wants way on her, and sculling gives a little
    // in still water. Starboard tiller (D) turns her right, which is -yaw.
    {
        float target = 0.0f;
        if (manned) {
            const float vf2 = r.vel[0] * fwd[0] + r.vel[1] * fwd[1];
            target = -r.tiller * std::min(V.turn_max, V.turn_still + V.turn_per_ms * std::fabs(vf2));
            if (vf2 < -0.05f) target = -target;   // going astern, the helm is the other way
        }
        r.yaw_rate += (target - r.yaw_rate) * (1.0f - std::exp(-dt / V.turn_tau));
    }

    // --- MOVE, and RAM what is in the way ---------------------------------
    const float prev[3] = {r.pos[0], r.pos[1], r.pos[2]};
    const float prev_yaw = r.yaw;
    const int before = r.contacts;
    r.yaw += r.yaw_rate * dt;
    // PILOTED, SHE GOES WHERE SHE POINTS: her way is turned with her bow, the
    // logs acting as a keel, so the wind only says how hard she is driven.
    if (manned) {
        const float f2[2] = {std::sin(r.yaw), std::cos(r.yaw)};
        const float along = r.vel[0] * f2[0] + r.vel[1] * f2[1];
        r.vel[0] = f2[0] * along;
        r.vel[1] = f2[1] * along;
    }
    r.pos[0] += r.vel[0] * dt;
    r.pos[2] += r.vel[1] * dt;
    const int now = count_aground(r, r.water_y);
    if (now > 0) {
        float pts[kHullPts][3];
        vessel_points(d, pts);
        const float sy2 = std::sin(r.yaw), cy2 = std::cos(r.yaw);
        const float y = r.water_y - V.draft_m + 0.02f;
        float worst = 0.0f, at[3] = {r.pos[0], y, r.pos[2]};
        for (int i = 0; i < kHullPts; ++i) {
            const float ox = pts[i][0] * cy2 + pts[i][1] * sy2;
            const float oz = -pts[i][0] * sy2 + pts[i][1] * cy2;
            if (!solid_(r.pos[0] + ox, r.water_y - pts[i][2] + 0.02f, r.pos[2] + oz)) continue;
            const float l = std::sqrt(ox * ox + oz * oz);
            if (l < 1e-4f) continue;
            const float n[2] = {ox / l, oz / l};
            // The point's own velocity: the raft's, plus its turn.
            const float vp[2] = {r.vel[0] + r.yaw_rate * oz, r.vel[1] - r.yaw_rate * ox};
            const float vn = vp[0] * n[0] + vp[1] * n[1];
            if (vn <= 0.0f) continue;
            // Take the way into the land off, with a little bounce.
            r.vel[0] -= n[0] * vn * 1.2f;
            r.vel[1] -= n[1] * vn * 1.2f;
            r.yaw_rate *= 0.5f;
            if (vn > worst) {
                worst = vn;
                at[0] = r.pos[0] + ox; at[2] = r.pos[2] + oz;
            }
        }
        if (worst > V.ram_safe_ms && r.ram_cd <= 0.0f) {
            Ram rm;
            rm.id = r.id;
            rm.speed = worst;
            rm.damage = (worst - V.ram_safe_ms) * V.ram_damage;
            for (int k = 0; k < 3; ++k) rm.at[k] = at[k];
            rams_.push_back(rm);
            r.ram_cd = V.ram_cooldown_s;
            damage(r.id, rm.damage);
        }
        // A step that CLOSED on the land is undone: backing off or sliding
        // clear is allowed, creeping up onto it a step at a time is not.
        if (worst > 0.0f || now > before) {
            r.pos[0] = prev[0];
            r.pos[2] = prev[2];
            r.yaw = prev_yaw;
        }
        // What it is pressed against, whether or not the step stood.
        r.contacts = now;
    } else {
        r.contacts = 0;
    }
    if (r.ram_cd > 0.0f) r.ram_cd -= dt;
}

void Rafts::sail_coef(const VesselDef& V, float alpha_deg, float& cl, float& cd) {
    if (alpha_deg <= 0.0f) {          // luffing: the wind along it or on its wrong face
        cl = 0.0f;
        cd = V.drag_min;
        return;
    }
    if (alpha_deg <= V.stall_deg) {   // attached: lift rising with the angle
        const float t = alpha_deg / V.stall_deg;
        cl = V.lift_max * t;
        cd = V.drag_min + 0.25f * t * t;
        return;
    }
    // Stalled: the lift falls away to nothing square to the wind, where it
    // is a flat plate and all drag.
    const float u = clampf((alpha_deg - V.stall_deg) / (90.0f - V.stall_deg), 0.0f, 1.0f);
    cl = V.lift_max * std::cos(u * 0.5f * kPi);
    const float knee = V.drag_min + 0.25f;
    cd = knee + (V.drag_flat - knee) * std::sin(u * 0.5f * kPi);
}

float Rafts::sail_trim(const VesselDef& V, float beta_deg, float& delta_deg, float& cn) {
    const float b = beta_deg * kPi / 180.0f;
    const float sb = std::sin(b), cb = std::cos(b);
    float best = -1e30f;
    delta_deg = 90.0f;
    cn = 0.0f;
    // From square across inwards, no further than the brace allows and
    // never so far that the wind meets the sail past square (attack over
    // 90 degrees is the same sail taken aback): the first of equals wins,
    // so a running sail stays square rather than braced hard over for
    // nothing.
    const int lo = int(std::ceil(V.brace_deg));
    const int lo_a = int(std::ceil(beta_deg - 90.0f));
    for (int d = 90; d >= lo && d >= lo_a; --d) {
        float cl, cd;
        sail_coef(V, beta_deg - float(d), cl, cd);
        const float x = cl * sb - cd * cb;
        if (x > best + 1e-6f) {
            best = x;
            delta_deg = float(d);
            cn = std::sqrt(cl * cl + cd * cd);
        }
    }
    return best / V.drag_flat;   // a running sail drives drag_flat
}

float Rafts::steady_speed(const VesselDef& V, float wind, float from_rad, float share) {
    // Under sail outside the no-go zone: the speed map. Otherwise what the
    // windage alone settles her at, along the bow: the air moves along
    // -(cos, sin) in (fore-aft, abeam), and only its fore-aft part counts.
    const float vt = sail_target(V, wind, std::fabs(from_rad) * 180.0f / kPi, share);
    if (vt > 0.0f) return vt;
    const float ax = -std::cos(from_rad) * wind, ay = -std::sin(from_rad) * wind;
    auto net = [&](float v) {
        const float px = ax - v, py = ay;
        const float A = std::sqrt(px * px + py * py);
        return V.windage * A * px - resistance(V, v);
    };
    float lo = -V.max_speed, hi = V.max_speed;
    if (net(hi) >= 0.0f) return hi;
    if (net(lo) <= 0.0f) return lo;
    for (int i = 0; i < 40; ++i) {
        const float m = 0.5f * (lo + hi);
        if (net(m) > 0.0f) lo = m; else hi = m;
    }
    return 0.5f * (lo + hi);
}

bool Rafts::save(const std::string& path, uint64_t field_id, std::string& err) const {
    std::ofstream f(path, std::ios::trunc);
    if (!f) { err = "cannot write " + path; return false; }
    f << "RAFT002 " << field_id << "\n";
    f << "aboard " << aboard_ << "\n";
    char line[512];
    for (const Raft& r : rafts_) {
        if (r.sinking) continue;   // what is going down is gone
        std::snprintf(line, sizeof line, "raft %u %s %.4f %.4f %.4f %.6f %.3f %d\n", r.id,
                      def(r).id.c_str(), double(r.pos[0]), double(r.pos[1]), double(r.pos[2]),
                      double(r.yaw), double(r.health), r.ladder);
        f << line;
    }
    f << "end\n";                // all of it, or it was cut short
    f.flush();
    return bool(f);
}

bool Rafts::load(const std::string& path, uint64_t field_id, std::string& err) {
    clear();
    std::ifstream f(path);
    if (!f) return true;   // a world where no raft was ever built
    std::string magic;
    uint64_t fid = 0;
    f >> magic >> fid;
    bool whole = magic == "RAFT001";      // which said no more when it was done
    if (!whole && magic != "RAFT002") { err = path + ": not a raft file"; return false; }
    if (fid != field_id) { err = path + ": another world's rafts"; return false; }
    std::string word;
    uint32_t want_aboard = 0;
    while (f >> word) {
        if (word == "end") {
            whole = true;
        } else if (word == "aboard") {
            f >> want_aboard;
        } else if (word == "raft") {
            uint32_t id = 0;
            std::string type;
            float x, y, z, yaw, health;
            int ladder = 0;
            f >> id >> type >> x >> y >> z >> yaw >> health >> ladder;
            if (!f) { err = path + ": a raft line is short"; return false; }
            const int t = table_ ? table_->find(type) : -1;
            if (t < 0) continue;   // a type the table has lost: the raft goes with it
            const float p[3] = {x, y, z};
            const uint32_t nid = add(t, p, yaw);
            Raft* r = find(nid);
            if (!r) continue;
            r->id = id;
            r->health = std::min(health, (*table_)[t].health);
            r->ladder = std::max(kLadderMin, std::min(kLadderMax, ladder));
            if (id >= next_id_) next_id_ = id + 1;
        } else {
            std::string rest;
            std::getline(f, rest);
        }
    }
    if (!whole) { err = path + " is truncated"; return false; }
    if (want_aboard && find(want_aboard)) { aboard_ = want_aboard; find(want_aboard)->helm = me_; }
    return true;
}

}  // namespace build
}  // namespace engine
