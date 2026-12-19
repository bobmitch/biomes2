#include "engine/guide/guide.h"

#include "engine/character/bird.h"
#include "engine/progress/dialogue.h"
#include "worldgen/assign/json_lite.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace engine {
namespace guide {

namespace {
const float kPi = 3.14159265f;
float clampf(float x, float a, float b) { return x < a ? a : (x > b ? b : x); }
float wrap(float a) {
    while (a > kPi) a -= 2.0f * kPi;
    while (a < -kPi) a += 2.0f * kPi;
    return a;
}
float flat_dist(const float a[3], const float b[3]) {
    const float dx = a[0] - b[0], dz = a[2] - b[2];
    return std::sqrt(dx * dx + dz * dz);
}
float dist3(const float a[3], const float b[3]) {
    const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}
}  // namespace

// ---- the table ----------------------------------------------------------------

bool GuideTable::load(const char* path, const progress::DialogueTable* dialogue, std::string& error) {
    visits_.clear();
    flight_ = Flight();
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        if (root.type != jsonlite::Value::Obj) throw std::runtime_error("not an object");
        if (root.has("flight")) {
            const jsonlite::Value& f = root.at("flight");
            struct N { const char* k; float* p; };
            const N nums[] = {{"arrive_m", &flight_.arrive_m}, {"arrive_up_m", &flight_.arrive_up_m},
                              {"cruise", &flight_.cruise},     {"glide", &flight_.glide},
                              {"circle_r", &flight_.circle_r}, {"circle_up", &flight_.circle_up},
                              {"land_min", &flight_.land_min}, {"land_max", &flight_.land_max},
                              {"follow_m", &flight_.follow_m}, {"listen_m", &flight_.listen_m},
                              {"retry_s", &flight_.retry_s},   {"leave_s", &flight_.leave_s},
                              {"flap_hz", &flight_.flap_hz},   {"turn", &flight_.turn}};
            for (const N& n : nums)
                if (f.has(n.k)) {
                    *n.p = float(f.number(n.k));
                    if (!(*n.p > 0.0f)) throw std::runtime_error(std::string("flight.") + n.k + " > 0");
                }
            if (flight_.land_max <= flight_.land_min) throw std::runtime_error("flight.land_max > land_min");
            if (flight_.listen_m < flight_.land_max) throw std::runtime_error("flight.listen_m >= land_max");
        }
        const jsonlite::Value& vv = root.at("visits");
        if (vv.type != jsonlite::Value::Obj) throw std::runtime_error("'visits' is an object keyed by id");
        for (const auto& e : vv.obj) {
            if (!e.first.empty() && e.first[0] == '_') continue;
            const jsonlite::Value& r = e.second;
            VisitDef d;
            d.id = e.first;
            d.conversation = r.string("conversation");
            if (dialogue && !dialogue->find(d.conversation))
                throw std::runtime_error(d.id + ": dialogue.json has no conversation '" + d.conversation + "'");
            if (r.has("night")) d.night = r.boolean("night");
            if (r.has("delay_s")) d.delay_s = float(r.number("delay_s"));
            if (d.delay_s < 0.0f) throw std::runtime_error(d.id + ": delay_s >= 0");
            visits_.push_back(d);
        }
    } catch (const std::exception& ex) {
        visits_.clear();
        error = std::string(path) + ": " + ex.what();
        return false;
    }
    return true;
}

const VisitDef* GuideTable::find(const std::string& id) const {
    for (const VisitDef& v : visits_)
        if (v.id == id) return &v;
    return nullptr;
}

// ---- the visits -------------------------------------------------------------

const char* Guide::state_name(State s) {
    switch (s) {
        case State::Waiting: return "waiting";
        case State::Arriving: return "arriving";
        case State::Circling: return "circling";
        case State::Landing: return "landing";
        case State::Perched: return "perched";
        case State::Leaving: return "leaving";
    }
    return "?";
}

bool Guide::visit(int player, const std::string& id, std::string& why) {
    const VisitDef* d = table_ ? table_->find(id) : nullptr;
    if (!d) { why = "guide.json has no visit '" + id + "'"; return false; }
    if (queued(id)) { why = "the visit '" + id + "' is already asked for"; return false; }
    Queued q;
    q.player = player;
    q.def = *d;
    q.wait = d->delay_s;
    queue_.push_back(q);
    return true;
}

bool Guide::queued(const std::string& id) const {
    if (active_ && cur_.id == id) return true;
    for (const Queued& q : queue_)
        if (q.def.id == id) return true;
    return false;
}

void Guide::clear() {
    queue_.clear();
    done_.clear();
    active_ = false;
    state_ = State::Waiting;
    heard_ = follow_ = false;
}

std::vector<std::pair<int, std::string> > Guide::take_done() {
    std::vector<std::pair<int, std::string> > out;
    out.swap(done_);
    return out;
}

void Guide::heard() {
    if (!active_ || heard_) return;
    heard_ = true;
    done_.push_back(std::make_pair(cur_player_, cur_.id));
}

bool Guide::can_listen(const float feet[3]) const {
    return active_ && state_ == State::Perched && !heard_ && table_ && flat_dist(feet, pos_) <= table_->flight().listen_m;
}

void Guide::start(const Queued& q, const float feet[3], const float fwd[3]) {
    const Flight& f = table_->flight();
    active_ = true;
    cur_ = q.def;
    cur_player_ = q.player;
    heard_ = follow_ = false;
    // Behind the camera, high: where nobody is looking.
    pos_[0] = feet[0] - fwd[0] * f.arrive_m;
    pos_[1] = feet[1] + f.arrive_up_m;
    pos_[2] = feet[2] - fwd[2] * f.arrive_m;
    for (int k = 0; k < 3; ++k) from_[k] = pos_[k];
    yaw_ = std::atan2(feet[0] - pos_[0], feet[2] - pos_[2]);
    pitch_ = roll_ = 0.0f;
    speed_ = f.cruise;
    retry_ = 0.0f;
    set_state(State::Arriving);
}

void Guide::fly_to(const float target[3], float speed, float dt, float vz_max) {
    const Flight& f = table_->flight();
    const float want = std::atan2(target[0] - pos_[0], target[2] - pos_[2]);
    const float d = wrap(want - yaw_);
    const float turn = clampf(d, -f.turn * dt, f.turn * dt);
    yaw_ = wrap(yaw_ + turn);
    speed_ += (speed - speed_) * clampf(dt * 1.5f, 0.0f, 1.0f);
    pos_[0] += std::sin(yaw_) * speed_ * dt;
    pos_[2] += std::cos(yaw_) * speed_ * dt;
    const float vz = clampf((target[1] - pos_[1]) * 0.8f, -vz_max, vz_max);
    pos_[1] += vz * dt;
    // Bank into a turn (+ roll: the left wing down, a turn to the left),
    // nose up climbing.
    const float rate = dt > 1e-5f ? turn / dt : 0.0f;
    roll_ += (clampf(rate * 0.45f, -0.7f, 0.7f) - roll_) * clampf(dt * 3.0f, 0.0f, 1.0f);
    pitch_ += (-std::atan2(vz, (std::max)(speed_, 1.0f)) - pitch_) * clampf(dt * 3.0f, 0.0f, 1.0f);
    pose_ = vz > 1.2f || speed_ < speed - 2.0f ? BirdAnimator::kFlap : BirdAnimator::kSoar;
}

void Guide::take_off(bool follow) {
    follow_ = follow;
    for (int k = 0; k < 3; k += 2) away_[k] = 0.0f;
    away_[0] = std::sin(yaw_);
    away_[2] = std::cos(yaw_);
    speed_ = 0.0f;
    set_state(State::Leaving);
}

void Guide::update(float dt, const World& w) {
    if (!table_ || dt <= 0.0f) return;
    const Flight& f = table_->flight();
    float feet[3] = {0, 0, 0}, fwd[3] = {0, 0, 1};
    const bool have = w.player && w.player(feet, fwd);
    for (Queued& q : queue_) q.wait -= dt;
    state_t_ += dt;

    if (!active_) {
        if (queue_.empty() || !have) return;
        const Queued& q = queue_.front();
        if (q.wait > 0.0f) return;
        if (!(w.can_come && w.can_come())) return;
        if (!q.def.night && w.daylight && !w.daylight()) return;
        const Queued go = q;
        queue_.pop_front();
        start(go, feet, fwd);
        return;
    }

    switch (state_) {
        case State::Waiting: break;
        case State::Arriving: {
            // To the circle over the player, on the side he comes from.
            float dx = pos_[0] - feet[0], dz = pos_[2] - feet[2];
            const float dl = std::sqrt(dx * dx + dz * dz);
            if (dl > 1e-3f) { dx /= dl; dz /= dl; } else { dx = 1.0f; dz = 0.0f; }
            const float entry[3] = {feet[0] + dx * f.circle_r, feet[1] + f.circle_up, feet[2] + dz * f.circle_r};
            fly_to(entry, f.cruise, dt, 6.0f);
            if (dist3(pos_, entry) < 6.0f || (dl < f.circle_r * 1.2f && state_t_ > 2.0f)) {
                circle_a_ = std::atan2(dz, dx);
                retry_ = 0.0f;
                set_state(State::Circling);
            }
            break;
        }
        case State::Circling: {
            // Round the player, a turn every ten seconds or so, coming down
            // to circle_up over them; and now and then a look for somewhere
            // to land.
            circle_a_ += (f.cruise / f.circle_r) * dt;
            const float ground = w.ground ? w.ground(pos_[0], pos_[2], pos_[1] + 50.0f) : feet[1];
            const float want[3] = {feet[0] + std::cos(circle_a_) * f.circle_r,
                                   (std::max)(feet[1] + f.circle_up, ground + 8.0f),
                                   feet[2] + std::sin(circle_a_) * f.circle_r};
            fly_to(want, f.cruise, dt, 4.0f);
            retry_ -= dt;
            if (retry_ <= 0.0f) {
                retry_ = f.retry_s;
                const bool ok = have && w.can_come && w.can_come() && (cur_.night || !w.daylight || w.daylight());
                float spot[3];
                if (ok && w.landing_spot && w.landing_spot(feet, fwd, f, spot)) {
                    for (int k = 0; k < 3; ++k) spot_[k] = spot[k];
                    // In from where he is now: 12 m out along that line and
                    // 5 m up, then down it.
                    float bx = pos_[0] - spot_[0], bz = pos_[2] - spot_[2];
                    const float bl = std::sqrt(bx * bx + bz * bz);
                    if (bl > 1e-3f) { bx /= bl; bz /= bl; } else { bx = 1.0f; bz = 0.0f; }
                    entry_[0] = spot_[0] + bx * 12.0f;
                    entry_[1] = spot_[1] + 5.0f;
                    entry_[2] = spot_[2] + bz * 12.0f;
                    entered_ = false;
                    set_state(State::Landing);
                }
            }
            break;
        }
        case State::Landing: {
            // The player walked off the spot before he was down: round again.
            if (have && flat_dist(feet, spot_) > f.land_max + 6.0f) {
                retry_ = 0.0f;
                set_state(State::Circling);
                break;
            }
            if (!entered_) {
                fly_to(entry_, f.glide, dt, 5.0f);
                pose_ = BirdAnimator::kGlide;
                if (dist3(pos_, entry_) < 3.0f || state_t_ > 20.0f) entered_ = true;
                break;
            }
            const float d = dist3(pos_, spot_);
            const float speed = (std::max)(1.2f, f.glide * (std::min)(1.0f, d / 9.0f));
            const float step = (std::min)(d, speed * dt);
            if (d > 1e-4f)
                for (int k = 0; k < 3; ++k) pos_[k] += (spot_[k] - pos_[k]) / d * step;
            const float hd = flat_dist(pos_, spot_);
            if (hd > 0.3f) yaw_ = std::atan2(spot_[0] - pos_[0], spot_[2] - pos_[2]);
            roll_ *= 1.0f - clampf(dt * 4.0f, 0.0f, 1.0f);
            pitch_ *= 1.0f - clampf(dt * 4.0f, 0.0f, 1.0f);
            speed_ = speed;
            pose_ = d > 6.0f ? BirdAnimator::kGlide : BirdAnimator::kFlare;
            if (d < 0.05f) {
                for (int k = 0; k < 3; ++k) pos_[k] = spot_[k];
                speed_ = 0.0f;
                pitch_ = roll_ = 0.0f;
                ++landings_;
                set_state(State::Perched);
            }
            break;
        }
        case State::Perched: {
            pose_ = BirdAnimator::kPerch;
            pitch_ = roll_ = 0.0f;
            if (have) {
                const float want = std::atan2(feet[0] - pos_[0], feet[2] - pos_[2]);
                yaw_ = wrap(yaw_ + clampf(wrap(want - yaw_), -3.0f * dt, 3.0f * dt));
            }
            if (heard_) take_off(false);
            else if (have && flat_dist(feet, pos_) > f.follow_m) {
                ++follows_;
                take_off(true);
            }
            break;
        }
        case State::Leaving: {
            const float t = state_t_;
            if (t < 0.9f) {
                // Up off the ground on hard beats.
                pose_ = BirdAnimator::kTakeoff;
                pos_[1] += 3.0f * dt;
                speed_ += 4.0f * dt;
                pos_[0] += away_[0] * speed_ * dt;
                pos_[2] += away_[2] * speed_ * dt;
                pitch_ = -0.4f;
                break;
            }
            if (follow_) {
                set_state(State::Arriving);
                break;
            }
            const float out[3] = {pos_[0] + away_[0] * 80.0f, pos_[1] + 30.0f, pos_[2] + away_[2] * 80.0f};
            fly_to(out, f.cruise, dt, 5.0f);
            if (t < 4.0f) pose_ = BirdAnimator::kFlap;
            if (t > f.leave_s) {
                active_ = false;
                set_state(State::Waiting);
            }
            break;
        }
    }
}

}  // namespace guide
}  // namespace engine
