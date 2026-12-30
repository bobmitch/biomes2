#include "engine/server/logs.h"

#include "engine/physics/physics_world.h"
#include "engine/trees/felling.h"
#include "engine/trees/tree_field.h"

#include <algorithm>
#include <cmath>

namespace engine {
namespace server {

namespace {

const float kGives = 40.0f, kGivesNoMore = 48.0f;         // a body for those within this of them
const float kRests = 0.3f;                                // m/s, at its faster end
// WHAT ANYBODY CAN PUT INTO A LOG. A sprint into one is 560 N s, which is 2.2 kJ in the lightest
// it is not merely knocked ahead by; a heave is 1300 N at a walk. A heavy one is said to go now a
// little faster and now a little slower than it does, and that is more the more it weighs.
const double kSpare = 3000.0, kSpareKg = 8.0;             // joules at once, and a kilo of it
const double kPower = 8000.0, kPowerKg = 10.0;            // ... and a second
const float  kStrength = 1500.0f, kStrengthS = 4500.0f;   // N s at once, and a second
const float  kAhead = 0.1f, kAheadS = 0.1f;               // metres, and seconds of its way: one log to the next
const float  kLeads = 6.0f;                               // m/s it is led at, and past that it is eased
const float  kSays = 0.1f;                                // seconds between one push told of and the next

float to_wood(const TreeFelling::Solid& s, const float p[3]) {
    float d[3], w[3], dd = 0.0f, wd = 0.0f, l2 = 0.0f;
    for (int k = 0; k < 3; ++k) { d[k] = s.b[k] - s.a[k]; w[k] = p[k] - s.a[k]; dd += d[k] * d[k]; wd += w[k] * d[k]; }
    const float t = dd > 1.0e-8f ? (std::max)(0.0f, (std::min)(1.0f, wd / dd)) : 0.0f;
    for (int k = 0; k < 3; ++k) l2 += (w[k] - d[k] * t) * (w[k] - d[k] * t);
    return (std::max)(0.0f, std::sqrt(l2) - s.r);
}
// From somebody's body, feet to head, as near as three places on it tell.
float to_body(const TreeFelling::Solid& s, const float feet[3]) {
    float best = 1.0e9f;
    for (float up : {0.1f, 0.85f, 1.6f}) {
        const float p[3] = {feet[0], feet[1] + up, feet[2]};
        best = (std::min)(best, to_wood(s, p));
    }
    return best;
}
void turn(const float q[4], const float v[3], float out[3]) {
    const float u[3] = {2.0f * (q[1] * v[2] - q[2] * v[1]), 2.0f * (q[2] * v[0] - q[0] * v[2]), 2.0f * (q[0] * v[1] - q[1] * v[0])};
    out[0] = v[0] + q[3] * u[0] + q[1] * u[2] - q[2] * u[1];
    out[1] = v[1] + q[3] * u[1] + q[2] * u[0] - q[0] * u[2];
    out[2] = v[2] + q[3] * u[2] + q[0] * u[1] - q[1] * u[0];
}
float length(const float v[3]) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
void shorten(float v[3], float most) {
    const float l = length(v);
    if (l > most) for (int k = 0; k < 3; ++k) v[k] *= most / l;
}
Place there(uint64_t key, const TreeFelling::Solid& s) {
    Place p;
    p.of = Place::Of::Log;
    p.key = key;
    for (int k = 0; k < 3; ++k) p.pos[k] = s.pos[k];
    for (int k = 0; k < 4; ++k) p.rot[k] = s.rot[k];
    return p;
}

// Led to where it is said to be. What two machines had differently -- it has changed hands --
// is further than a log goes in the time, and is not seen as a leap.
void lead_to(TreeFelling& wood, uint64_t key, const TreeFelling::Solid& s, const Tracks::Seen& at, float dt) {
    float d2 = 0.0f, r2 = 0.0f;
    for (int k = 0; k < 3; ++k) d2 += (at.p.pos[k] - s.pos[k]) * (at.p.pos[k] - s.pos[k]);
    for (int k = 0; k < 4; ++k) r2 += (at.p.rot[k] - s.rot[k]) * (at.p.rot[k] - s.rot[k]);
    if (d2 + r2 < 1.0e-10f) return;
    if (!at.cut && d2 <= (0.02f + kLeads * dt) * (0.02f + kLeads * dt)) { wood.lead(key, at.p.pos, at.p.rot, dt); return; }
    float was[3], q[4];
    const bool seen = wood.drawn(key, was, q);
    wood.lead(key, at.p.pos, at.p.rot, 0.0f);
    if (seen) wood.ease(key, was, q);
}

}  // namespace

// --- the host's ---------------------------------------------------------------------

void LentLogs::init(TreeFelling& wood, PhysicsWorld& physics, Bodies& bodies, float sea) {
    wood_ = &wood;
    physics_ = &physics;
    bodies_ = &bodies;
    sea_ = sea;
    bodies.holds = [this](int player, uint64_t log) { const auto l = lent_.find(log); return l != lent_.end() && l->second.player == player; };
    bodies.could = [this](uint64_t log, const Place& p, double said) { return could(log, p, said); };
}

float LentLogs::off(uint64_t log, const float feet[3]) const {
    TreeFelling::Solid s;
    return wood_->solid(log, s) ? to_body(s, feet) : 1.0e9f;
}

Why LentLogs::hold(const Request& q, const float feet[3]) {
    if (!wood_) return Why::NotReady;
    const auto had = lent_.find(q.target);
    if (q.count == 0) {
        if (had == lent_.end() || had->second.player != q.player) return Why::NotYours;
        // Believed by the same rule as any place of it, and there is nothing to pay for a lie.
        Place p;
        p.of = Place::Of::Log;
        p.key = q.target;
        for (int k = 0; k < 3; ++k) p.pos[k] = q.point[k];
        for (int k = 0; k < 4; ++k) p.rot[k] = q.rot[k];
        Place last;
        double when = 0.0;
        TreeFelling::Solid s;
        const bool some = bodies_->log_at(q.target, last, when);
        if (!some && wood_->solid(q.target, s)) last = there(q.target, s);
        const float d = std::sqrt((p.pos[0] - last.pos[0]) * (p.pos[0] - last.pos[0]) + (p.pos[1] - last.pos[1]) * (p.pos[1] - last.pos[1]) + (p.pos[2] - last.pos[2]) * (p.pos[2] - last.pos[2]));
        float v[3], w[3];
        for (int k = 0; k < 3; ++k) { v[k] = q.vel[k]; w[k] = q.spin[k]; }
        shorten(v, 8.0f);
        shorten(w, 12.0f);
        const float moved = float((std::max)(0.0, now_ - bodies_->log_heard(q.target)));
        if (d <= 1.0f + Bodies::kLogFastest * (std::min)(moved, 1.0f)) back(q.target, p.pos, p.rot, v, w);
        else back(q.target, some ? last.pos : nullptr, some ? last.rot : nullptr, nullptr, nullptr);
        return Why::None;
    }
    TreeFelling::Solid s;
    if (!wood_->solid(q.target, s) || !s.body) return Why::NotThere;
    if (had != lent_.end() && had->second.player == q.player) return Why::None;
    // Within reach of them, or of one they have hold of and have run into it.
    bool near_it = to_body(s, feet) <= kAtLog + 3.0f;
    int n = 0;
    for (const auto& l : lent_) {
        if (l.second.player != q.player) continue;
        ++n;
        TreeFelling::Solid o;
        if (near_it || !wood_->solid(l.first, o)) continue;
        for (int i = 0; i <= 8; ++i) {
            float p[3];
            for (int k = 0; k < 3; ++k) p[k] = o.a[k] + (o.b[k] - o.a[k]) * float(i) / 8.0f;
            near_it = near_it || to_wood(s, p) < o.r + 2.0f;
        }
    }
    if (!near_it) return Why::OutOfReach;
    if (n >= kMostLogs) return Why::TooMany;
    // Somebody is at it already.
    const auto h = at_.find(q.target);
    if (h != at_.end() && now_ - h->second < 0.5) return Why::Taken;
    if (had != lent_.end()) {
        float at[3];
        if (where && where(had->second.player, at) && to_body(s, at) <= kAtLog) return Why::Taken;
    }
    Lent l;
    l.player = q.player;
    lent_[q.target] = l;
    wood_->hold(q.target, q.player);
    bodies_->take_log(q.target, there(q.target, s), now_);
    ++tally.lent;
    return Why::None;
}

// Physics' again: from there, going so; or from where it is, as it goes.
void LentLogs::back(uint64_t log, const float* pos, const float* rot, const float* vel, const float* spin) {
    TreeFelling::Solid s;
    float was[3], q[4], v[3] = {0, 0, 0}, w[3] = {0, 0, 0};
    if (wood_->solid(log, s)) {
        const bool seen = wood_->drawn(log, was, q);
        physics_->body_velocity(s.body, v, w);
        wood_->hold(log, 0);
        wood_->put_there(log, pos ? pos : s.pos, rot ? rot : s.rot, vel ? vel : v, spin ? spin : w);
        if (seen) wood_->ease(log, was, q);
    }
    bodies_->leave_log(log);
    lent_.erase(log);
    ++tally.taken_back;
}

void LentLogs::forget(int player) {
    std::vector<uint64_t> his;
    for (const auto& l : lent_) if (l.second.player == player) his.push_back(l.first);
    for (uint64_t k : his) back(k, nullptr, nullptr, nullptr, nullptr);
    strength_.erase(player);
}

// In the water, or where the waves are that may have it up on one.
bool LentLogs::in_sea(const float mid[3], float r) const {
    return mid[1] - r < sea_ + 0.5f || (bed && mid[1] - r < sea_ + 8.0f && bed(mid[0], mid[2]) < sea_ - 1.0f);
}

// NOBODY THROWS ONE ABOUT. Out of the water, what it gains in speed and height is no more than
// they can have put into it. In it the sea lifts as much as it likes, and how fast is all.
bool LentLogs::could(uint64_t log, const Place& p, double said) {
    const auto it = lent_.find(log);
    TreeFelling::Solid s;
    if (it == lent_.end() || !wood_->solid(log, s)) return false;
    Lent& l = it->second;
    // Its middle, there.
    float at[3], m[3], back_to[4] = {-s.rot[0], -s.rot[1], -s.rot[2], s.rot[3]};
    for (int k = 0; k < 3; ++k) m[k] = 0.5f * (s.a[k] + s.b[k]) - s.pos[k];
    turn(back_to, m, at);
    turn(p.rot, at, m);
    for (int k = 0; k < 3; ++k) m[k] += p.pos[k];
    const double most = kSpare + kSpareKg * double(s.mass);
    double spare = most, energy = 0.0;
    const double g = double(PhysicsWorld::kGravity);
    if (l.any) {
        const double took = (std::max)(1.0 / 60.0, said - l.said);
        double v2 = 0.0;
        for (int k = 0; k < 3; ++k) v2 += double(m[k] - l.mid[k]) * double(m[k] - l.mid[k]) / (took * took);
        energy = double(s.mass) * (0.5 * v2 + g * double(m[1]));
        spare = (std::min)(most, l.spare + (kPower + kPowerKg * double(s.mass)) * took);
        const bool wet = in_sea(m, s.r) || in_sea(l.mid, s.r);
        if (!wet && energy > l.energy) {
            spare -= energy - l.energy;
            if (spare < 0.0) { ++tally.flung; return false; }
        } else if (wet) spare = most;
    } else energy = double(s.mass) * g * double(m[1]);
    l.any = true;
    for (int k = 0; k < 3; ++k) l.mid[k] = m[k];
    l.said = said;
    l.energy = energy;
    l.spare = spare;
    return true;
}

bool LentLogs::pushed(uint64_t log, const float impulse[3], const float at[3]) {
    const auto it = lent_.find(log);
    if (it == lent_.end()) {
        TreeFelling::Solid s;
        if (!wood_->solid(log, s) || !s.body) return false;
        physics_->push_body(s.body, impulse, at);
        return true;
    }
    if (!tell) return false;
    Event e;
    e.tell = Tell::Lean;
    e.key = log;
    for (int k = 0; k < 3; ++k) { e.at[k] = at[k]; e.push[k] = (std::max)(-kMostPush, (std::min)(kMostPush, impulse[k])); }
    tell(it->second.player, e);
    ++tally.leans;
    return true;
}

Why LentLogs::lean(const Request& q, const float feet[3]) {
    TreeFelling::Solid s;
    if (!wood_ || !wood_->solid(q.target, s)) return Why::NotThere;
    if (s.held == q.player) return Why::NotReady;            // theirs since they asked, and pushed already
    if (to_body(s, feet) > kAtLog + 3.0f || to_wood(s, q.point) > 2.5f) return Why::OutOfReach;
    auto had = strength_.find(q.player);
    if (had == strength_.end()) had = strength_.insert(std::make_pair(q.player, kStrength)).first;
    float j[3] = {q.vel[0], q.vel[1], q.vel[2]};
    shorten(j, had->second);
    had->second -= length(j);
    return pushed(q.target, j, q.point) ? Why::None : Why::NotThere;
}

void LentLogs::here(float dt) {
    if (!wood_) return;
    for (auto& l : leaning_) l.second.since += dt;
    if (!physics_->met().empty()) {
        std::vector<uint64_t> all;
        wood_->logs(all);
        for (const PhysicsWorld::Met& m : physics_->met()) {
            if (!m.pressed) continue;
            for (uint64_t k : all) {
                TreeFelling::Solid s;
                if (!wood_->solid(k, s) || s.body != m.body) continue;
                at_[k] = now_;
                const auto l = lent_.find(k);
                if (l == lent_.end()) break;
                float feet[3];
                if (!where || !where(l->second.player, feet) || to_body(s, feet) > kAtLog) { back(k, nullptr, nullptr, nullptr, nullptr); break; }
                Leaning& q = leaning_[k];
                for (int c = 0; c < 3; ++c) { q.j[c] += m.impulse[c]; q.at[c] = m.at[c]; }
                break;
            }
        }
    }
    for (auto it = leaning_.begin(); it != leaning_.end();) {
        Leaning& q = it->second;
        if (q.since < kSays) { ++it; continue; }
        if (length(q.j) > 0.5f) { pushed(it->first, q.j, q.at); q = Leaning(); q.since = 0.0f; ++it; }
        else it = leaning_.erase(it);
    }
}

void LentLogs::step(float dt, double now) {
    if (!wood_) return;
    now_ = now;
    for (auto& s : strength_) s.second = (std::min)(kStrength, s.second + kStrengthS * dt);
    for (auto it = at_.begin(); it != at_.end();) it = now - it->second > 1.0 ? at_.erase(it) : std::next(it);
    std::vector<uint64_t> gone, lost;
    for (auto& l : lent_) {
        TreeFelling::Solid s;
        // Split, or another world's.
        if (!wood_->solid(l.first, s) || s.held != l.second.player) { gone.push_back(l.first); continue; }
        float feet[3];
        const bool quiet = now - bodies_->log_heard(l.first) > double(kSilent);
        if (!where || !where(l.second.player, feet) || to_body(s, feet) > kLogLeft + 8.0f || quiet) {
            tally.silent += quiet ? 1 : 0;
            lost.push_back(l.first);
            continue;
        }
        Tracks::Seen at;
        if (bodies_->log_drawn(l.first, at)) lead_to(*wood_, l.first, s, at, dt);
    }
    for (uint64_t k : gone) { bodies_->leave_log(k); lent_.erase(k); }
    for (uint64_t k : lost) back(k, nullptr, nullptr, nullptr, nullptr);
}

// --- a guest's ------------------------------------------------------------------------

void OwnLogs::init(TreeFelling& wood, PhysicsWorld& physics, int me) {
    wood_ = &wood;
    physics_ = &physics;
    me_ = me;
}

void OwnLogs::clear() {
    if (wood_) for (const auto& l : logs_) wood_->embody(l.first, false);
    logs_.clear();
}

uint64_t OwnLogs::by_body(uint32_t body) const {
    TreeFelling::Solid s;
    for (const auto& l : logs_) if (wood_->solid(l.first, s) && s.body == body) return l.first;
    return 0;
}

// They are at it, or one of theirs has run into it.
void OwnLogs::touch(uint64_t key, Log& l) {
    if (l.is == Is::Asked || l.is == Is::Mine || l.wait > 0.0f) return;
    TreeFelling::Solid s;
    if (!wood_->solid(key, s) || !s.body) return;
    int n = 0;
    for (const auto& o : logs_) n += o.second.is != Is::Told ? 1 : 0;
    if (l.is == Is::Told && n >= kMostLogs) return;
    // At once, if nobody else is known to have it. From where it is seen, going as it is seen to.
    if (!l.free && (s.held == 0 || s.held == me_)) {
        float v[3] = {0, 0, 0}, w[3] = {0, 0, 0};
        physics_->body_velocity(s.body, v, w);
        wood_->set_led(key, false);
        physics_->set_body_velocity(s.body, v, w);
        l.free = true;
    }
    l.is = Is::Asked;
    l.word = false;
    l.waited = 0.0f;
    l.turn = ++turns_;
    ++tally.asked;
    Request q;
    q.ask = Ask::Hold;
    q.target = key;
    q.count = 1;
    const uint32_t turn = l.turn;
    ask(q, [this, key, turn](const Answer& a) {
        const auto it = logs_.find(key);
        if (it == logs_.end() || it->second.turn != turn) {
            // It is out of their hands again already: nobody is to go on having it for them.
            if (a.ok && (it == logs_.end() || it->second.is == Is::Told)) {
                TreeFelling::Solid s;
                Request g;
                g.ask = Ask::Hold;
                g.target = key;
                g.count = 0;
                if (wood_->solid(key, s)) {
                    for (int k = 0; k < 3; ++k) g.point[k] = s.pos[k];
                    for (int k = 0; k < 4; ++k) g.rot[k] = s.rot[k];
                }
                ask(g, nullptr);
            }
            return;
        }
        Log& l = it->second;
        if (l.is != Is::Asked) return;
        if (!a.ok) {
            ++tally.refused;
            l.wait = 1.0f;
            follow(key, l);
            return;
        }
        l.is = Is::Mine;
        l.left = 0.0f;
        TreeFelling::Solid s;
        if (!l.free && wood_->solid(key, s) && s.body) {
            float v[3] = {0, 0, 0}, w[3] = {0, 0, 0};
            physics_->body_velocity(s.body, v, w);
            wood_->set_led(key, false);
            physics_->set_body_velocity(s.body, v, w);
            l.free = true;
        }
    });
}

void OwnLogs::let_go(uint64_t key, Log& l) {
    TreeFelling::Solid s;
    if (!wood_->solid(key, s)) return;
    Request q;
    q.ask = Ask::Hold;
    q.target = key;
    q.count = 0;
    bool active = false;
    float pos[3], rot[4];
    if (!physics_->body_pose(s.body, pos, rot, active)) { for (int k = 0; k < 3; ++k) pos[k] = s.pos[k]; for (int k = 0; k < 4; ++k) rot[k] = s.rot[k]; }
    for (int k = 0; k < 3; ++k) q.point[k] = pos[k];
    for (int k = 0; k < 4; ++k) q.rot[k] = rot[k];
    physics_->body_velocity(s.body, q.vel, q.spin);
    shorten(q.vel, 50.0f);
    shorten(q.spin, 50.0f);
    l.is = Is::Back;
    l.answered = false;
    l.waited = 0.0f;
    l.turn = ++turns_;
    ++tally.given;
    const uint32_t turn = l.turn;
    ask(q, [this, key, turn](const Answer&) {
        const auto it = logs_.find(key);
        if (it == logs_.end() || it->second.turn != turn) return;
        it->second.answered = true;
        it->second.when = moment();
    });
}

void OwnLogs::follow(uint64_t key, Log& l) {
    l.is = Is::Told;
    if (!l.free) return;
    l.free = false;
    float was[3], q[4];
    const bool seen = wood_->drawn(key, was, q);
    wood_->set_led(key, true);
    Tracks::Seen at;
    if (!told(key, at)) return;
    wood_->lead(key, at.p.pos, at.p.rot, 0.0f);
    if (!seen) return;
    wood_->ease(key, was, q);
    tally.worst = (std::max)(tally.worst, std::sqrt((was[0] - at.p.pos[0]) * (was[0] - at.p.pos[0]) + (was[1] - at.p.pos[1]) * (was[1] - at.p.pos[1]) + (was[2] - at.p.pos[2]) * (was[2] - at.p.pos[2])));
}

void OwnLogs::frame(float dt, const float* feet) {
    if (!wood_ || dt <= 0.0f) return;
    here_ = feet != nullptr;
    if (feet) for (int k = 0; k < 3; ++k) feet_[k] = feet[k];
    wood_->run_ease(dt);
    // A body for every one that is near, and none for the rest.
    std::vector<uint64_t> all;
    wood_->logs(all);
    for (auto it = logs_.begin(); it != logs_.end();) {
        TreeFelling::Solid s;
        if (wood_->solid(it->first, s) && s.body) { ++it; continue; }
        it = logs_.erase(it);                                      // split, or made anew
    }
    for (uint64_t k : all) {
        TreeFelling::Solid s;
        if (!wood_->solid(k, s)) continue;
        const auto it = logs_.find(k);
        Tracks::Seen at;
        const bool any = told(k, at);
        if (it == logs_.end()) {
            if (!any) continue;                                    // not to be seen yet
            wood_->lead(k, at.p.pos, at.p.rot, 0.0f);
            wood_->solid(k, s);
            if (to_body(s, feet_) > kGives) continue;
            wood_->embody(k, true);
            logs_[k] = Log();
            continue;
        }
        Log& l = it->second;
        l.wait = (std::max)(0.0f, l.wait - dt);
        l.since += dt;
        if (!l.free) {
            // Where it is said to be.
            if (any) lead_to(*wood_, k, s, at, dt);
            if (l.is == Is::Told && to_body(s, feet_) > kGivesNoMore) { wood_->embody(k, false); logs_.erase(it); }
            continue;
        }
        l.left += dt;
        if (l.is == Is::Mine) {
            // By the host's word it is, and then is not.
            l.word = l.word || s.held == me_;
            if (l.word && s.held != me_) {
                // What was last said to them of where it is, is from before it was theirs.
                ++tally.lost;
                l.wait = 0.5f;
                l.is = Is::Back;
                l.answered = true;
                l.when = moment();
                l.waited = 0.0f;
                l.turn = ++turns_;
                continue;
            }
            float v[3] = {0, 0, 0}, w[3] = {0, 0, 0}, len = 0.0f;
            physics_->body_velocity(s.body, v, w);
            for (int c = 0; c < 3; ++c) len += (s.b[c] - s.a[c]) * (s.b[c] - s.a[c]);
            const bool rests = length(v) + 0.5f * std::sqrt(len) * length(w) < kRests;
            if (!here_ || to_body(s, feet_) > kLogLeft || (l.left > 1.5f && (rests || physics_->in_water(s.body))) || l.left > 6.0f) let_go(k, l);
        } else if (l.is == Is::Back) {
            l.waited += dt;
            if ((any && l.answered && at.said >= l.when) || l.waited > 3.0f) follow(k, l);
        }
    }
    if (!here_) return;
    // What they are against.
    for (const PhysicsWorld::Met& m : physics_->met()) {
        const uint64_t k = m.pressed ? by_body(m.body) : 0;
        if (k == 0) continue;
        Log& l = logs_[k];
        l.left = 0.0f;
        touch(k, l);
        if (l.free) { for (float& j : l.j) j = 0.0f; continue; }
        // It is somebody else's to move: they are told what this one does to it.
        for (int c = 0; c < 3; ++c) { l.j[c] += m.impulse[c]; l.at[c] = m.at[c]; }
    }
    for (auto& q : logs_) {
        Log& l = q.second;
        if (l.since < kSays || length(l.j) < 0.5f) continue;
        Request r;
        r.ask = Ask::Lean;
        r.target = q.first;
        shorten(l.j, kMostPush);
        for (int c = 0; c < 3; ++c) { r.vel[c] = l.j[c]; r.point[c] = l.at[c]; l.j[c] = 0.0f; }
        l.since = 0.0f;
        ++tally.leans;
        ask(r, nullptr);
    }
    // Two that lie against each other: the knock one has just been given is the other's this step.
    run_into();
}

void OwnLogs::step(float dt) {
    if (!wood_ || dt <= 0.0f) return;
    for (auto& q : logs_) {
        if (!q.second.free) continue;
        TreeFelling::Solid s;
        float pos[3], rot[4];
        bool active = false;
        if (!wood_->solid(q.first, s) || !physics_->body_pose(s.body, pos, rot, active)) continue;
        wood_->is_at(q.first, pos, rot);
        // A log on the ground has arrived when it creeps (felling.cpp).
        float v[3] = {0, 0, 0}, w[3] = {0, 0, 0};
        physics_->body_velocity(s.body, v, w);
        if (active && q.second.left > TreeFelling::kRestFor && !physics_->in_water(s.body) && length(v) + length(w) * s.r < TreeFelling::kRestSpeed) physics_->rest_body(s.body);
    }
    run_into();
}

// ONE THAT IS THEIRS, ABOUT TO RUN INTO ONE THAT IS NOT YET: that is theirs before it is
// struck. Against one that is led, all of the blow would be lost.
void OwnLogs::run_into() {
    std::vector<uint64_t> met;
    for (const auto& q : logs_) {
        TreeFelling::Solid s;
        float v[3] = {0, 0, 0}, w[3] = {0, 0, 0};
        if (!q.second.free || !wood_->solid(q.first, s) || !physics_->body_velocity(s.body, v, w) || length(v) < kRests) continue;
        for (const auto& o : logs_) {
            TreeFelling::Solid t;
            if (o.second.free || !wood_->solid(o.first, t)) continue;
            const float near_it = s.r + kAhead + kAheadS * length(v);
            for (int i = 0; i <= 8; ++i) {
                float p[3];
                for (int k = 0; k < 3; ++k) p[k] = s.a[k] + (s.b[k] - s.a[k]) * float(i) / 8.0f;
                if (to_wood(t, p) < near_it) { met.push_back(o.first); break; }
            }
        }
    }
    for (uint64_t k : met) { Log& l = logs_[k]; l.left = 0.0f; touch(k, l); }
}

void OwnLogs::leant(const Event& e) {
    const auto it = logs_.find(e.key);
    TreeFelling::Solid s;
    if (it == logs_.end() || !it->second.free || !wood_->solid(e.key, s)) return;
    // Where on it that was: it has moved since.
    float at[3];
    for (int k = 0; k < 3; ++k) at[k] = e.at[k];
    if (to_wood(s, at) > 0.5f) for (int k = 0; k < 3; ++k) at[k] = 0.5f * (s.a[k] + s.b[k]);
    physics_->push_body(s.body, e.push, at);
}

void OwnLogs::places(std::vector<Place>& out) const {
    out.clear();
    for (const auto& q : logs_) {
        TreeFelling::Solid s;
        if (q.second.free && (q.second.is == Is::Mine || q.second.is == Is::Asked) && wood_->solid(q.first, s)) out.push_back(there(q.first, s));
    }
}

bool OwnLogs::drawn(uint64_t log, float pos[3], float rot[4]) const {
    return wood_ && logs_.count(log) && wood_->drawn(log, pos, rot);
}

void OwnLogs::draw(const std::vector<uint64_t>& keys, std::vector<TreeGpuInstance>& wood) const {
    for (size_t i = 0; i < wood.size() && i < keys.size(); ++i) if (keys[i]) drawn(keys[i], wood[i].pos, wood[i].rot);
}

}  // namespace server
}  // namespace engine
