#include "engine/mobs/combat.h"

#include "engine/player/swing_volume.h"

#include <algorithm>
#include <cmath>

namespace engine {
namespace mobs {

void body_capsule(Size s, float& radius, float& height) {
    switch (s) {
        case Size::Small: radius = 0.3f; height = 0.8f; break;
        case Size::Large: radius = 0.6f; height = 2.4f; break;
        case Size::Giant: radius = 0.7f; height = 5.1f; break;
        case Size::Human:
        default: radius = 0.4f; height = 1.8f; break;
    }
}

float strike_height(Size s) {
    float r = 0.4f, h = 1.8f;
    body_capsule(s, r, h);
    return s == Size::Giant ? 1.2f : h * 0.5f;
}

int creature_hit_shapes(const CreatureKind& K, const Mob& m, float scale, const QuadAnimator* pose,
                        QuadHitCapsule out[3]) {
    if (K.quadruped()) {
        if (pose && pose->ready()) return pose->hit_capsules(K.body, m.pos, m.yaw, out);
        return quad_hit_capsules(K.body, scale, m.pos, m.yaw, out);
    }
    float r = 0.4f, h = 1.8f;
    body_capsule(K.size, r, h);
    const float len = h - 2.0f * r > 0.0f ? h - 2.0f * r : 0.0f;
    out[0].a[0] = m.pos[0]; out[0].a[1] = m.pos[1] + r;       out[0].a[2] = m.pos[2];
    out[0].b[0] = m.pos[0]; out[0].b[1] = m.pos[1] + r + len; out[0].b[2] = m.pos[2];
    out[0].r = r;
    return 1;
}

const Combat::Swing* Combat::find(uint32_t id) const {
    const auto it = swings_.find(id);
    return it == swings_.end() ? nullptr : &it->second;
}

bool Combat::winding_up(uint32_t id) const {
    const Swing* s = find(id);
    return s && s->windup > 0.0f;
}

bool Combat::busy(uint32_t id) const {
    const Swing* s = find(id);
    return s && (s->windup > 0.0f || s->recover > 0.0f);
}

bool Combat::committed(uint32_t id) const {
    const Swing* s = find(id);
    return s && (s->windup > 0.0f ? s->windup <= s->commit : s->follow > 0.0f);
}

bool Combat::swing_u(uint32_t id, float after_s, float& u, float back) const {
    const Swing* s = find(id);
    if (!s || staggered(id)) return false;
    if (s->windup > 0.0f) { u = s->whole > 1e-4f ? (std::max)(-1.0f, -(s->windup + back) / s->whole) : 0.0f; return true; }
    if (s->recover <= 0.0f || s->since >= after_s) return false;
    u = (std::max)(0.0f, s->since - back) / after_s;
    return true;
}

bool Combat::blow(uint32_t id, float& lands, int& player) const {
    const Swing* s = find(id);
    if (!s || staggered(id)) return false;
    if (s->windup <= 0.0f && (s->recover <= 0.0f || s->since >= kTold)) return false;
    lands = s->windup > 0.0f ? s->windup : -s->since;
    player = s->target == 0 ? s->player : 0;
    return true;
}

float Combat::windup_left(uint32_t id) const {
    const Swing* s = find(id);
    return s && s->windup > 0.0f ? s->windup : 0.0f;
}

namespace {
const Combat::Target kNobody;
const Combat::Target& of(const std::vector<Combat::Target>& players, int id) {
    for (const Combat::Target& t : players)
        if (t.player == id) return t;
    return kNobody;
}
}  // namespace

namespace {
// Got round it as it began: out of the width it may turn within.
bool got_round(const CreatureKind& K, const float pos0[3], float yaw0, const float at[3]) {
    if (K.attack.track_deg >= 360.0f) return false;
    const float x = at[0] - pos0[0], z = at[2] - pos0[2], h = std::sqrt(x * x + z * z);
    return h > 1e-4f && (x * std::sin(yaw0) + z * std::cos(yaw0)) / h < std::cos(K.attack.track_deg * 0.5f * 0.017453293f);
}
}  // namespace

bool Combat::finds(const CreatureKind& K, const float pos[3], float yaw, const float pos0[3], float yaw0,
                   const float feet[3], float chest, float& d) {
    // Chest to chest (strike_height).
    const float to[3] = {feet[0] - pos[0], (feet[1] + chest) - (pos[1] + strike_height(K.size)), feet[2] - pos[2]};
    d = std::sqrt(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
    const float h = std::sqrt(to[0] * to[0] + to[2] * to[2]);
    bool lands = d <= K.attack.reach_m && !got_round(K, pos0, yaw0, feet);
    if (lands && h > 1e-4f) {
        const float fwd[3] = {std::sin(yaw), 0.0f, std::cos(yaw)};
        const float dot = (fwd[0] * to[0] + fwd[2] * to[2]) / h;
        lands = dot >= std::cos(K.attack.arc_deg * 0.5f * 0.017453293f);
    }
    return lands;
}

Combat::Blow Combat::blow_of(const CreatureTable& t, const Mob& m) {
    const CreatureKind& K = t.kinds[size_t(m.kind)];
    Blow b;
    b.id = m.id;
    b.kind = m.kind;
    // A starred creature hits harder (ADR-017 decision 1).
    b.damage = K.attack.damage * t.level(m.stars).damage;
    b.types = K.attack.types;
    b.stamina = K.attack.stamina;
    b.poise = K.attack.poise * t.level(m.stars).poise;
    for (int k = 0; k < 3; ++k) b.from[k] = m.pos[k];
    return b;
}

void Combat::settle(const Asked& a, Met how, bool late) {
    const bool piece = how == Met::Missed && build_ && build_(a.from, a.dir, a.reach, a.damage, -1.0f, a.is.player);
    ++(how == Met::Missed && !piece ? missed_ : landed_);
    Settled s = a.is;
    s.how = how;
    s.late = late;
    note(s);
}

bool Combat::judged(uint32_t id, uint64_t serial, int player, Met how) {
    for (size_t i = 0; i < asked_.size(); ++i) {
        if (asked_[i].is.id != id || asked_[i].is.serial != serial || asked_[i].is.player != player) continue;
        const Asked a = asked_[i];
        asked_.erase(asked_.begin() + std::ptrdiff_t(i));
        settle(a, how, false);
        return true;
    }
    return false;
}

bool Combat::begin(const Mob& m, uint32_t target, int player) {
    if (!table_ || m.kind < 0 || size_t(m.kind) >= table_->kinds.size()) return false;
    const CreatureKind::Attack& a = table_->kinds[size_t(m.kind)].attack;
    if (a.damage <= 0.0f) return false;
    const Swing* old = find(m.id);
    if (old && old->serial != m.serial) swings_.erase(m.id);
    if (busy(m.id) || staggered(m.id)) return false;
    Swing& s = swings_[m.id];
    s.serial = m.serial;
    // A windup of zero would land in this same frame's update, which is
    // fine: the player simply has no telegraph.
    s.windup = a.windup_s > 0.0f ? a.windup_s : 1e-6f;
    s.recover = 0.0f;
    s.whole = s.windup;
    s.since = 0.0f;
    s.target = target;
    s.player = player;
    s.commit = a.commit_s;
    s.follow = 0.0f;
    s.yaw0 = m.yaw;
    s.seen = false;
    s.vel[0] = s.vel[1] = 0.0f;
    for (int k = 0; k < 3; ++k) s.pos0[k] = m.pos[k];
    started_.push_back(m.id);
    return true;
}

bool Combat::drive(const Mob& m, const std::vector<Mob>& live, const std::vector<Target>& players, float& yaw, float& speed) const {
    const Swing* s = find(m.id);
    if (!table_ || !s || s->serial != m.serial || s->windup <= 0.0f || staggered(m.id) || m.kind < 0 || size_t(m.kind) >= table_->kinds.size()) return false;
    const CreatureKind& K = table_->kinds[size_t(m.kind)];
    const CreatureKind::Attack& a = K.attack;
    if (!a.presses()) return false;
    const Target& p = of(players, s->player);
    yaw = m.yaw;
    speed = 0.0f;
    const float* at = s->target == 0 && p.present ? p.feet : nullptr;
    if (s->target != 0)
        for (const Mob& o : live)
            if (o.id == s->target) { at = o.pos; break; }
    const float dx = at ? at[0] - m.pos[0] : 0.0f, dz = at ? at[2] - m.pos[2] : 0.0f;
    const float d = std::sqrt(dx * dx + dz * dz);
    if (at && d > 1e-3f && s->windup > s->commit) {
        const float half = a.track_deg * 0.5f * 0.017453293f;
        float off = std::atan2(dx + s->vel[0] * s->commit, dz + s->vel[1] * s->commit) - s->yaw0;
        off -= 6.2831853f * std::floor((off + 3.14159265f) / 6.2831853f);
        yaw = s->yaw0 + (std::max)(-half, (std::min)(half, off));
    }
    if (a.leap_m > 0.0f) {
        // Not through whoever it comes down on.
        const float body = 0.9f;
        if (s->windup <= a.leap_s) speed = a.leap_m / a.leap_s * (at ? (std::min)(1.0f, (std::max)(0.0f, (d - body) / 0.2f)) : 1.0f);
        return true;
    }
    // To half a metre inside its reach, not on top of them; and not off the
    // way it happens to face while it is still turning.
    if (at && d > 1e-3f) {
        const float near_m = (std::max)(0.8f, a.reach_m - 0.5f);
        const float facing = (dx * std::sin(m.yaw) + dz * std::cos(m.yaw)) / d;
        speed = (a.advance >= 2 ? K.run_speed : K.walk_speed) * (std::min)(1.0f, (std::max)(0.0f, (d - near_m) / 0.25f)) * (std::max)(0.0f, facing);
    }
    return true;
}

std::vector<Combat::Slam> Combat::take_slams() {
    std::vector<Slam> out;
    out.swap(slams_);
    return out;
}

const Poise* Combat::poise(uint32_t id) const {
    const auto it = poise_.find(id);
    return it == poise_.end() ? nullptr : &it->second.p;
}

float Combat::poise_max(const Mob& m) const {
    if (!table_ || m.kind < 0 || size_t(m.kind) >= table_->kinds.size()) return 0.0f;
    return table_->kinds[size_t(m.kind)].poise * table_->level(m.stars).poise;
}

void Combat::drop_swing(uint32_t id) {
    const auto s = swings_.find(id);
    if (s == swings_.end()) return;
    s->second.windup = 0.0f;
    s->second.follow = 0.0f;
    s->second.since = 1e6f;       // its move is over
}

bool Combat::wear(const Mob& m, float amount, float dx, float dz) {
    const float max = poise_max(m);
    if (max <= 0.0f || amount <= 0.0f) return false;
    Held& h = poise_[m.id];
    if (h.serial != m.serial) { h = Held(); h.serial = m.serial; }   // another creature had this id
    if (!h.p.blow(amount, max, table_->kinds[size_t(m.kind)].stagger_s, table_->poise_immune_s)) {
        if (!h.p.staggered()) flinched_.push_back(m.id);
        return false;
    }
    const float l = std::sqrt(dx * dx + dz * dz);
    if (l > 1e-4f) { dx /= l; dz /= l; }
    h.p.struck(dx, dz, std::sin(m.yaw), std::cos(m.yaw));
    drop_swing(m.id);
    staggered_.push_back(m.id);
    return true;
}

void Combat::update(float dt, const std::vector<Mob>& live, const std::vector<Target>& players, const HitFn& hit) {
    if (!table_) return;
    for (size_t i = 0; i < asked_.size();) {
        if ((asked_[i].t += dt) < kWaits) { ++i; continue; }
        const Asked a = asked_[i];
        asked_.erase(asked_.begin() + std::ptrdiff_t(i));
        settle(a, Met::Missed, true);
    }
    for (auto& h : poise_) h.second.p.update(dt, table_->poise_back_s);
    for (const Mob& m : live) {
        const auto it = swings_.find(m.id);
        if (it == swings_.end()) continue;
        if (it->second.serial != m.serial) { swings_.erase(it); continue; }   // another creature had this id
        Swing& s = it->second;
        const Target& p = of(players, s.player);
        s.follow = (std::max)(0.0f, s.follow - dt);
        if (s.windup <= 0.0f) s.since += dt;
        if (s.windup > 0.0f) {
            const float* at = s.target == 0 && &p != &kNobody ? p.feet : nullptr;
            if (s.target != 0)
                for (const Mob& o : live)
                    if (o.id == s.target) { at = o.pos; break; }
            if (at && dt > 0.0f) {
                const float k = 1.0f - std::exp(-dt / 0.05f);
                for (int c = 0; c < 2 && s.seen; ++c) s.vel[c] += ((at[c * 2] - s.at[c * 2]) / dt - s.vel[c]) * k;
                for (int c = 0; c < 3; ++c) s.at[c] = at[c];
                s.seen = true;
            }
            s.windup -= dt;
            if (s.windup > 0.0f) continue;
            // The blow lands. Still in reach, and still faced?
            const CreatureKind& K = table_->kinds[size_t(m.kind)];
            // A starred creature hits harder (ADR-017 decision 1).
            const float dmg = K.attack.damage * table_->level(m.stars).damage;
            const float knock = K.attack.poise * table_->level(m.stars).poise;
            s.windup = 0.0f;
            s.recover = K.attack.recover_s;
            s.follow = K.attack.follow_s;
            if (K.attack.leap_m > 0.0f) slams_.push_back({m.id, {m.pos[0], m.pos[1], m.pos[2]}, m.yaw});
            bool lands = false;
            float player_d = -1.0f;
            // A blow aimed at a CREATURE (ADR-017 decision 4): the same
            // reach, chest to chest, and the same arc, against that one.
            if (s.target != 0) {
                const Mob* v = nullptr;
                for (const Mob& o : live)
                    if (o.id == s.target) { v = &o; break; }
                float vd = -1.0f;
                if (v && v->kind >= 0 && size_t(v->kind) < table_->kinds.size()) {
                    float vr = 0.4f, vh = 1.8f;
                    body_capsule(table_->kinds[size_t(v->kind)].size, vr, vh);
                    const float to[3] = {v->pos[0] - m.pos[0], (v->pos[1] + vh * 0.5f) - (m.pos[1] + strike_height(K.size)),
                                         v->pos[2] - m.pos[2]};
                    const float d = std::sqrt(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
                    const float h = std::sqrt(to[0] * to[0] + to[2] * to[2]);
                    // Its body's radius counts: a blow reaches the surface,
                    // and a sheep's middle is further off than its flank.
                    bool hit = d <= K.attack.reach_m + vr;
                    if (hit && h > 1e-4f) {
                        const float fwd[3] = {std::sin(m.yaw), 0.0f, std::cos(m.yaw)};
                        hit = (fwd[0] * to[0] + fwd[2] * to[2]) / h >= std::cos(K.attack.arc_deg * 0.5f * 0.017453293f);
                    }
                    if (hit && !got_round(K, s.pos0, s.yaw0, v->pos)) vd = d;
                }
                if (build_) {
                    const float from[3] = {m.pos[0], m.pos[1] + strike_height(K.size), m.pos[2]};
                    const float dir[3] = {std::sin(m.yaw), 0.0f, std::cos(m.yaw)};
                    if (build_(from, dir, K.attack.reach_m, dmg, vd, 0)) {
                        ++landed_;
                        continue;
                    }
                }
                if (vd >= 0.0f) {
                    ++landed_;
                    CreatureBlow b;
                    b.attacker = m.id;
                    b.victim = s.target;
                    b.kind = m.kind;
                    b.damage = dmg;
                    b.types = K.attack.types;
                    b.poise = knock;
                    for (int k = 0; k < 3; ++k) b.from[k] = m.pos[k];
                    creature_blows_.push_back(b);
                } else {
                    ++missed_;
                }
                continue;
            }
            Asked now;
            now.is.id = m.id;
            now.is.serial = m.serial;
            now.is.player = s.player;
            if (p.judges) {
                // Theirs to say, by where they are when they see it land.
                now.reach = K.attack.reach_m;
                now.damage = dmg;
                for (int k = 0; k < 3; ++k) now.from[k] = m.pos[k] + (k == 1 ? strike_height(K.size) : 0.0f);
                now.dir[0] = std::sin(m.yaw);
                now.dir[1] = 0.0f;
                now.dir[2] = std::cos(m.yaw);
                asked_.push_back(now);
                continue;
            }
            if (p.present) lands = finds(K, m.pos, m.yaw, s.pos0, s.yaw0, p.feet, p.chest, player_d);
            // WHAT IS IN THE WAY. Asked before the player is hurt, so a
            // piece nearer than they are takes the blow instead -- one
            // swing, one target, which is the axe's rule turned round.
            if (build_) {
                const float from[3] = {m.pos[0], m.pos[1] + strike_height(K.size), m.pos[2]};
                const float dir[3] = {std::sin(m.yaw), 0.0f, std::cos(m.yaw)};
                if (build_(from, dir, K.attack.reach_m, dmg,
                           lands ? player_d : -1.0f, s.player)) {
                    ++landed_;
                    note(now.is);
                    continue;
                }
            }
            if (lands) {
                ++landed_;
                Blow b = blow_of(*table_, m);
                b.player = s.player;
                met_ = Met::Body;
                if (hit) hit(b);
                now.is.how = met_;
            } else {
                ++missed_;
            }
            note(now.is);
        } else if (s.recover > 0.0f) {
            s.recover -= dt;
            if (s.recover < 0.0f) s.recover = 0.0f;
        }
    }
    // Forget what is no longer live (killed, or frozen with its zone).
    if (swings_.empty() && poise_.empty()) return;
    std::unordered_map<uint32_t, bool> alive;
    for (const Mob& m : live) alive[m.id] = true;
    for (auto it = swings_.begin(); it != swings_.end();)
        it = alive.count(it->first) ? std::next(it) : swings_.erase(it);
    for (auto it = poise_.begin(); it != poise_.end();)
        it = alive.count(it->first) ? std::next(it) : poise_.erase(it);
}

bool Combat::hit(std::vector<Mob>& live, uint32_t id, float damage, bool& died) {
    died = false;
    for (Mob& m : live) {
        if (m.id != id) continue;
        m.health -= damage;
        if (m.health <= 0.0f) {
            m.health = 0.0f;
            died = true;
        }
        return true;
    }
    return false;
}

uint32_t Combat::strike(std::vector<Mob>& live, const float eye[3], const float dir[3], float reach,
                        float damage, bool& died, float point[3]) {
    died = false;
    if (!table_ || damage <= 0.0f) return 0;
    std::vector<player::SwingShape> shapes;
    for (const Mob& m : live) {
        if (m.kind < 0 || size_t(m.kind) >= table_->kinds.size()) continue;
        const CreatureKind& K = table_->kinds[size_t(m.kind)];
        QuadHitCapsule c[3];
        const int n = creature_hit_shapes(K, m, K.scale * table_->level(m.stars).scale, nullptr, c);
        for (int i = 0; i < n; ++i) {
            player::SwingShape s;
            for (int k = 0; k < 3; ++k) { s.a[k] = c[i].a[k]; s.b[k] = c[i].b[k]; }
            s.r = c[i].r;
            s.solid = false;
            s.owner = m.id;
            shapes.push_back(s);
        }
    }
    player::SwingVolume v;
    for (int k = 0; k < 3; ++k) { v.origin[k] = eye[k]; v.dir[k] = dir[k]; }
    v.reach = reach;
    v.arc_deg = v.arc_v_deg = 0.0f;   // the centre ray alone
    v.head_r = 0.0f;
    const std::vector<player::SwingHit> hits = player::sweep(v, shapes);
    if (hits.empty()) return 0;
    if (point)
        for (int k = 0; k < 3; ++k) point[k] = hits[0].point[k];
    hit(live, hits[0].owner, damage, died);
    return hits[0].owner;
}

std::vector<Combat::CreatureBlow> Combat::take_creature_blows() {
    std::vector<CreatureBlow> out;
    out.swap(creature_blows_);
    return out;
}

std::vector<uint32_t> Combat::take_started() {
    std::vector<uint32_t> out;
    out.swap(started_);
    return out;
}

std::vector<uint32_t> Combat::take_staggered() {
    std::vector<uint32_t> out;
    out.swap(staggered_);
    return out;
}

std::vector<uint32_t> Combat::take_flinched() {
    std::vector<uint32_t> out;
    out.swap(flinched_);
    return out;
}

void Combat::clear() {
    poise_.clear();
    staggered_.clear();
    slams_.clear();
    flinched_.clear();
    swings_.clear();
    started_.clear();
    creature_blows_.clear();
    asked_.clear();
    settled_.clear();
    landed_ = missed_ = 0;
}

}  // namespace mobs
}  // namespace engine
