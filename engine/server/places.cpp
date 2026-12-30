#include "engine/server/places.h"

#include <algorithm>
#include <cmath>

namespace engine {
namespace server {

namespace {

// Of two places on one vessel, or on none; from one to the other there is no telling.
float flat(const Place& a, const Place& b) { return a.on != b.on ? 0.0f : std::hypot(a.pos[0] - b.pos[0], a.pos[2] - b.pos[2]); }
float apart(const Place& a, const Place& b) { return a.on != b.on ? 0.0f : std::hypot(flat(a, b), a.pos[1] - b.pos[1]); }

// Between two moments of one path, `u` of the way.
Place between(const Place& a, const Place& b, float u) {
    Place p = u < 0.5f ? a : b;
    if (a.on != b.on) return p;
    for (int k = 0; k < 3; ++k) p.pos[k] = a.pos[k] + (b.pos[k] - a.pos[k]) * u;
    p.yaw = a.yaw + std::remainder(b.yaw - a.yaw, 6.2831853f) * u;
    p.speed = a.speed + (b.speed - a.speed) * u;
    p.pitch = a.pitch + (b.pitch - a.pitch) * u;
    float dot = 0.0f, l2 = 0.0f;
    for (int k = 0; k < 4; ++k) dot += a.rot[k] * b.rot[k];
    const float s = dot < 0.0f ? -1.0f : 1.0f;
    for (int k = 0; k < 4; ++k) { p.rot[k] = s * a.rot[k] * (1.0f - u) + b.rot[k] * u; l2 += p.rot[k] * p.rot[k]; }
    if (l2 > 1.0e-6f) for (float& q : p.rot) q /= std::sqrt(l2);
    return p;
}

}  // namespace

// --- the other end's clock --------------------------------------------------------

void ClockGuess::hear(double when, double here) {
    const double off = when - here;
    // Two seconds late is a bad moment; two seconds late twenty times over is another clock.
    low_ = any_ && off < best_ - 2.0 ? low_ + 1 : 0;
    if (!any_ || off > best_ + 2.0 || low_ >= 20) {
        best_ = shown_ = off;
        at_ = since_ = here;
        any_ = true;
        low_ = heard_[0] = heard_[1] = 0;
        return;
    }
    best_ = (std::max)(best_, off);
    if (here - since_ > 1.0 && heard_[1] >= 10) {
        half_[0] = half_[1]; heard_[0] = heard_[1];
        heard_[1] = 0;
        since_ = here;
    }
    half_[1] = heard_[1]++ ? (std::max)(half_[1], off) : off;
    // Not one of them near it any more: it is their clock that has changed.
    if (heard_[0] && best_ > (std::max)(half_[0], half_[1]) + 0.04) best_ = (std::max)(half_[0], half_[1]);
}

// Two clocks do not run quite alike: the best there has been is believed less by the
// second. What is shown goes to it gently, or everything drawn by it would start.
void ClockGuess::run(double here) {
    const double dt = here - at_;
    at_ = here;
    if (!any_ || dt <= 0.0) return;
    best_ -= 0.002 * dt;
    const double d = best_ - shown_, most = (std::max)(0.05, 0.5 * std::fabs(d)) * dt;
    shown_ += (std::max)(-most, (std::min)(most, d));
}

// --- what a player's machine keeps ---------------------------------------------------

void Tracks::hear(const Places& p) {
    clock_.hear(p.when, here_);
    for (const Place& q : p.all) {
        Moment m;
        m.t = p.when - double(q.ago);
        m.p = q;
        ++tally.heard;
        add(Key(int(q.of), q.key), m, false);
    }
}

void Tracks::told(const Place& p, double when) {
    Moment m;
    m.t = when;
    m.p = p;
    add(Key(int(p.of), p.key), m, true);
}

void Tracks::gone(Place::Of of, uint64_t key, double when, bool died) {
    const auto it = tracks_.find(Key(int(of), key));
    if (it == tracks_.end() || it->second.m.empty()) return;
    Track& t = it->second;
    // Nothing is known of it past this, whatever its clock said.
    while (t.m.size() > 1 && t.m.back().t > when) t.m.pop_back();
    Moment m = t.m.back();
    m.t = (std::max)(m.t, when);
    m.end = true;
    m.died = died;
    t.m.push_back(m);
}

// It is where the first of them says until the second: nothing was seen of the way, or
// it lay here and lies there (a number handed out again, in a world loaded anew).
bool Tracks::jumps(const Moment& a, const Moment& b) {
    if (a.p.still && b.p.still && apart(a.p, b.p) > 0.5f) return true;
    return a.end || a.p.cuts != b.p.cuts || (!a.p.still && !a.held && b.t - a.t > double(kLost + 1.5f * kPace[a.p.pace & 3]));
}

void Tracks::add(const Key& k, const Moment& m, bool sure) {
    Track& t = tracks_[k];
    size_t i = t.m.size();
    while (i > 0 && t.m[i - 1].t > m.t + 1.0e-6) --i;
    // Where it lies is as the event has it, to the last figure; a place is within a
    // quarter of a centimetre of that.
    auto lies = [](const Moment& at, Moment& q) {
        if (!at.p.still || !q.p.still || at.end || q.end || at.p.on != q.p.on || apart(at.p, q.p) > 0.02f) return false;
        // One put where they stood is told of it then, not when they next set out.
        if (at.p.of == Place::Of::Person && at.p.cuts != q.p.cuts) return false;
        // Where they are and no more: standing there they may have aimed, crouched or lain down since.
        if (at.p.of == Place::Of::Person) { for (int k = 0; k < 3; ++k) q.p.pos[k] = at.p.pos[k]; return true; }
        const int pace = q.p.pace;
        q.p = at.p;
        q.p.pace = pace;
        return true;
    };
    if (i > 0 && t.m[i - 1].t > m.t - 1.0e-6) {          // the same moment again
        if (!sure || t.m[i - 1].end) return;
        t.m[i - 1] = m;
        for (size_t k = i; k < t.m.size() && lies(m, t.m[k]); ++k) {}
        return;
    }
    if (i < t.m.size() && (i == 0 || (t.set && m.t < t.at))) {   // before anything that is still of use
        ++tally.late;
        for (size_t k = i; sure && k < t.m.size() && lies(m, t.m[k]); ++k) {}
        return;
    }
    // One that has stood here since long ago set out only just now, not then: as long
    // ago as it takes to have come so far.
    if (i > 0 && i == t.m.size() && t.m.back().p.still && !m.p.still && !jumps(t.m.back(), m)) {
        const float pace = kPace[m.p.pace & 3];
        // How fast a log or a drop goes is not said, and a body's speed is slow to rise.
        const bool body = m.p.of == Place::Of::Creature || m.p.of == Place::Of::Person;
        const float took = (std::max)(pace, (std::min)(0.5f, apart(t.m.back().p, m.p) / (std::max)(body ? 2.0f : 4.0f, m.p.speed)));
        if (m.t - t.m.back().t > double(took) + 1.0e-3) {
            Moment stood = t.m.back();
            stood.t = m.t - double(took);
            if (runs(stood.p.act)) stood.p.act_t += float(stood.t - t.m.back().t);
            stood.held = true;
            // Its clock ran on while it stood, and nothing is seen of putting that back.
            if (t.set && t.at > stood.t) t.at = stood.t;
            t.m.push_back(stood);
            i = t.m.size();
        }
    }
    t.m.insert(t.m.begin() + std::ptrdiff_t(i), m);
    if (!sure && i > 0) lies(t.m[i - 1], t.m[i]);
    for (size_t k = i + 1; sure && k < t.m.size() && lies(t.m[i], t.m[k]); ++k) {}
    while (t.m.size() > 256) t.m.pop_front();
}

size_t Tracks::before(const Track& t) {
    size_t i = 0;
    while (i + 1 < t.m.size() && t.m[i + 1].t <= t.at) ++i;
    return i;
}

void Tracks::update(float dt) {
    if (dt <= 0.0f) return;
    here_ += double(dt);
    clock_.run(here_);
    const double now = clock_.now(here_);
    bool stalled = false;
    for (auto it = tracks_.begin(); it != tracks_.end();) {
        Track& t = it->second;
        t.cut = false;
        if (t.m.empty()) { it = tracks_.erase(it); continue; }
        const Moment& last = t.m.back();
        if (!clock_.any()) clock_.hear(last.t, here_);        // nothing but events yet
        const double goal = now - double(kPast[last.p.pace & 3]) - double(slack_);
        if (!t.set) {                                         // seen for the first time
            t.at = goal;
            t.set = true;
        }
        const size_t was = before(t);
        // Past what this frame takes: with that in it a long frame ran faster than a short one.
        const double behind = goal - double(dt) - t.at;
        const bool lost = std::fabs(behind) > double(kLost);
        if (lost) {
            t.at = goal;
        } else t.at += double(dt) * (std::max)(0.5, (std::min)(1.5, 1.0 + 4.0 * behind));
        const bool rests = last.p.still || last.end;
        const bool dry = !rests && t.at > last.t;
        if (dry) {
            t.at = last.t;
            // Of those that come often: one that has gone out of the others' reach is
            // sent less, and the word of that may be what has not come.
            if (!t.dry && last.p.pace == 0 && !(ours && ours(it->first))) { ++tally.stalls; stalled = true; }
        }
        t.dry = dry;
        const size_t is = before(t);
        // Still not heard of, or not drawn at the word there is of it yet, it stands where it
        // was: it is put somewhere when that is another place, and not every frame till then.
        const bool stands = is == was && (is + 1 >= t.m.size() || jumps(t.m[is], t.m[is + 1]));
        t.cut = lost && !stands;
        for (size_t k = was; k < is; ++k) t.cut = t.cut || jumps(t.m[k], t.m[k + 1]);
        if (t.cut) ++tally.cuts;
        for (size_t k = 0; k < is; ++k) t.m.pop_front();
        // Done with: at its end, and nothing after it for a while.
        // From when that was seen, not when it was: word of a death may be older than that when it
        // comes, and whoever draws it has yet to ask.
        const bool ends = t.m.size() == 1 && t.m[0].end && t.at >= t.m[0].t;
        t.ended = !ends ? -1.0 : t.ended < 0.0 ? here_ : t.ended;
        const bool over = t.m.size() == 1 && ((ends && here_ - t.ended > double(kLost)) ||
                                              (it->first.first == int(Place::Of::Person) && now - t.m[0].t > double(kAway)));
        it = over ? tracks_.erase(it) : std::next(it);
    }
    // A line that does not bring them in time is given more, at once, and it is taken
    // back slowly.
    if (stalled) slack_ = (std::min)(kMostSlack, slack_ + 0.05f);
    else slack_ = (std::max)(0.0f, slack_ - 0.01f * dt);
}

bool Tracks::drawn(Place::Of of, uint64_t key, Seen& out) const {
    const auto it = tracks_.find(Key(int(of), key));
    if (it == tracks_.end() || !it->second.set || it->second.m.empty()) return false;
    const Track& t = it->second;
    const Moment& a = t.m[before(t)];
    if (t.at < a.t || a.end) return false;                    // not yet, or no longer
    out = Seen();
    out.at = t.at;
    out.said = a.t;
    out.cut = t.cut;
    out.p = a.p;
    const size_t i = before(t);
    const Moment* b = i + 1 < t.m.size() ? &t.m[i + 1] : nullptr;
    if (b && !jumps(a, *b) && !b->end) {
        out.p = between(a.p, b->p, float((t.at - a.t) / (b->t - a.t)));
        out.gap = a.held ? kLost : float(b->t - a.t);         // when it really set out is not known
    }
    // What runs on by the second, from whichever of the two says it.
    const Moment& says = a.p.blow || !b || jumps(a, *b) ? a : *b;
    out.p.blow = says.p.blow;
    out.p.at = says.p.at;
    out.p.lands = says.p.blow ? float(says.t + double(says.p.lands) - t.at) : 0.0f;
    out.p.stagger = (std::max)(0.0f, a.p.stagger - float(t.at - a.t));
    out.p.fore = a.p.fore;
    if (out.p.blow && a.p.stagger > 0.0f && &says == &a) out.p.blow = false;
    at_what(a, b && !jumps(a, *b) && !b->end ? b : nullptr, t.at, out.p);
    return true;
}

// One that runs began when it says, whichever word of it is the first to come; before
// that the one before it goes on, and past its own end is for whoever draws it to see. A
// guard says when it was struck and not when it went up, which is when it was first told of.
void Tracks::at_what(const Moment& a, const Moment* b, double at, Place& p) {
    p.act = a.p.act;
    p.with = a.p.with;
    p.act_t = a.p.act_t + (runs(a.p.act) ? float(at - a.t) : 0.0f);
    if (!b) return;
    const Place& q = b->p;
    const double began = runs(q.act) && (q.act != Act::Guard || a.p.act == Act::Guard) ? b->t - double(q.act_t) : b->t;
    if (runs(q.act) && began <= at) {
        p.act = q.act;
        p.with = q.with;
        p.act_t = float(at - began);
        return;
    }
    if (runs(a.p.act)) return;
    if (q.act == a.p.act && q.with == a.p.with) p.act_t = a.p.act_t + (q.act_t - a.p.act_t) * float((at - a.t) / (b->t - a.t));
    // Through to the moment it left the hand.
    else if (a.p.act == Act::Throw && q.act == Act::Thrown && began > a.t) p.act_t = a.p.act_t * float(1.0 - (at - a.t) / (began - a.t));
}

bool Tracks::next(Place::Of of, uint64_t key, Place& p, double& when) const {
    const auto it = tracks_.find(Key(int(of), key));
    if (it == tracks_.end() || !it->second.set || it->second.m.empty()) return false;
    const size_t i = before(it->second) + 1;
    if (i >= it->second.m.size() || it->second.m[i].end) return false;
    p = it->second.m[i].p;
    when = it->second.m[i].t;
    return true;
}

bool Tracks::coming(Place::Of of, uint64_t key) const {
    const auto it = tracks_.find(Key(int(of), key));
    return it != tracks_.end() && !it->second.m.empty() && (!it->second.set || it->second.at < it->second.m.front().t);
}

bool Tracks::died(Place::Of of, uint64_t key) const {
    const auto it = tracks_.find(Key(int(of), key));
    if (it == tracks_.end() || it->second.m.empty()) return false;
    const Moment& a = it->second.m[before(it->second)];
    return a.end && a.died && it->second.at >= a.t;
}

std::vector<Tracks::Key> Tracks::all() const {
    std::vector<Key> k;
    for (const auto& t : tracks_) k.push_back(t.first);
    return k;
}

bool Tracks::newest(Place::Of of, uint64_t key, Place& p, double& when) const {
    const auto it = tracks_.find(Key(int(of), key));
    if (it == tracks_.end() || it->second.m.empty()) return false;
    p = it->second.m.back().p;
    when = it->second.m.back().t;
    return true;
}

// --- what the host keeps of people ---------------------------------------------------

void Bodies::let_jump(int player, const float at[3]) {
    Seat& s = seats_[player];
    s.jump = s.to_known = true;
    for (int k = 0; k < 3; ++k) s.to[k] = at[k];
}

void Bodies::take(int player, const Places& p, double here) {
    for (const Place& q : p.all) {
        if (q.of == Place::Of::Person && q.key == uint64_t(player)) { take(seats_[player], q, p.when, here, Rule()); continue; }
        if (q.of == Place::Of::Log) {
            const auto l = logs_.find(q.key);
            if (l == logs_.end() || !holds || !holds(player, q.key)) { ++tally.absurd; continue; }
            Rule r;
            r.fastest = kLogFastest;
            r.falling = kLogFalling;
            // The first is from where THEY saw it, which is a moment ago.
            r.slack = l->second.said < 0.0 ? 4.0f : kLogSlack;
            r.could = [&](double said) { return !could || could(q.key, q, said); };
            take(l->second, q, p.when, here, r);
            continue;
        }
        const auto v = q.of == Place::Of::Vessel && q.key <= 0xFFFFFFFFull ? vessels_.find(uint32_t(q.key)) : vessels_.end();
        // Of themselves alone, and of what is theirs to steer.
        if (v == vessels_.end() || !steers || !steers(player, v->first)) { ++tally.absurd; continue; }
        take(v->second, q, p.when, here, Rule());
    }
}

bool Bodies::world(const Place& p, float at[3]) const {
    if (p.on != 0) return deck && deck(p.on, p.pos, at);
    for (int k = 0; k < 3; ++k) at[k] = p.pos[k];
    return true;
}

void Bodies::take(Seat& s, const Place& q, double when, double here, const Rule& rule) {
    s.clock.hear(when, here);
    const double said = when - double(q.ago);
    if (s.any && said <= s.said) return;
    float at[3];
    if (!world(q, at)) { ++tally.absurd; return; }             // on no vessel there is
    // As long as they say it took, but no longer than it has.
    // Both of what is allowed on top are spent: said over and over, they are no way to go far.
    const double gone_by = (std::max)(0.0, here - s.came), may = (std::min)(s.spare, 0.5) + gone_by;
    const double took = s.any ? (std::min)(said - s.said, may) : 0.0;
    float shoved = (std::max)(0.0f, s.shoved - rule.slack * float(gone_by)), stepped = (std::max)(0.0f, s.stepped - kDeckSlack * float(gone_by));
    const bool there = !s.to_known || (std::hypot(at[0] - s.to[0], at[2] - s.to[2]) < 12.0f && std::fabs(at[1] - s.to[1]) < 12.0f);
    const bool jumps = !s.any || (s.jump && there);
    if (s.any && !jumps) {
        // On one deck, by where they were on it. On or off one, by where that is, give or
        // take how much sooner they have her than we do, and the step ashore (leave_m).
        const bool same = q.on == s.last.on;
        const float* from = same && q.on != 0 ? s.last.pos : s.at;
        const float* to = same && q.on != 0 ? q.pos : at;
        const float over = (std::max)(0.0f, (std::max)(std::hypot(to[0] - from[0], to[2] - from[2]) - rule.fastest * float(took), std::fabs(to[1] - from[1]) - rule.falling * float(took)));
        const float by_shove = (std::min)(over, (std::max)(0.0f, rule.slack - shoved)), by_step = over - by_shove;
        if (by_step > (same ? 0.0f : (std::max)(0.0f, kDeckSlack - stepped))) { ++tally.absurd; return; }
        if (!rule.could) { shoved += by_shove; stepped += by_step; }          // a log's is asked in another way
    }
    if (rule.could && !rule.could(said)) { ++tally.absurd; return; }
    if (s.any && jumps) s.cuts = (s.cuts + 1) % kCuts;
    if (there) s.jump = s.to_known = false;
    s.last = q;
    s.last.ago = 0.0f;
    s.last.cuts = s.cuts;
    for (int k = 0; k < 3; ++k) s.at[k] = at[k];
    s.said = said;
    s.came = here;
    s.spare = s.any ? may - took : 0.5;
    s.shoved = shoved;
    s.stepped = stepped;
    // On our clock, and never before the one before it.
    s.when = (std::max)(s.any ? s.when + 1.0e-3 : 0.0, ours(s, said, here));
    s.any = true;
    Places one;
    one.when = when;
    one.all.assign(1, q);
    one.all[0].cuts = s.cuts;
    s.seen.hear(one);
    ++tally.taken;
}

// What was said of her when she was last theirs is not of now, and is past by its stamp:
// so her seat is new, and the first place given has to be near where she is.
void Bodies::take_helm(uint32_t vessel, const Place& there, double here) {
    Seat& s = vessels_[vessel];
    s = Seat();
    s.last = there;
    for (int k = 0; k < 3; ++k) s.at[k] = there.pos[k];
    s.said = -1.0e12;
    s.came = s.when = here;
    s.any = true;
}

void Bodies::take_log(uint64_t log, const Place& there, double here) {
    Seat& s = logs_[log];
    s = Seat();
    s.last = there;
    for (int k = 0; k < 3; ++k) s.at[k] = there.pos[k];
    s.said = -1.0e12;
    s.came = s.when = here;
    s.any = true;
}

bool Bodies::log_at(uint64_t log, Place& p, double& when) const {
    const auto it = logs_.find(log);
    if (it == logs_.end() || it->second.said < 0.0) return false;
    p = it->second.last;
    when = it->second.when;
    return true;
}

bool Bodies::log_drawn(uint64_t log, Tracks::Seen& at) const {
    const auto it = logs_.find(log);
    return it != logs_.end() && it->second.seen.drawn(Place::Of::Log, log, at);
}

double Bodies::log_heard(uint64_t log) const {
    const auto it = logs_.find(log);
    return it == logs_.end() ? -1.0e9 : it->second.came;
}

bool Bodies::vessel_at(uint32_t vessel, Place& p, double& when) const {
    const auto it = vessels_.find(vessel);
    if (it == vessels_.end()) return false;
    p = it->second.last;
    when = it->second.when;
    return true;
}

bool Bodies::vessel_drawn(uint32_t vessel, Tracks::Seen& at) const {
    const auto it = vessels_.find(vessel);
    return it != vessels_.end() && it->second.seen.drawn(Place::Of::Vessel, vessel, at);
}

double Bodies::ours(const Seat& s, double theirs, double here) const {
    return s.clock.any() ? (std::min)(here, here + (theirs - s.clock.now(here))) : here;
}

void Bodies::run(double here) {
    const float dt = ran_ < 0.0 ? 0.0f : float(here - ran_);
    ran_ = here;
    for (auto& s : seats_) {
        s.second.clock.run(here);
        s.second.seen.update(dt);
    }
    for (auto& s : vessels_) {
        s.second.clock.run(here);
        s.second.seen.update(dt);
    }
    for (auto& s : logs_) {
        s.second.clock.run(here);
        s.second.seen.update(dt);
    }
}

double Bodies::look(int player, const PersonState& is, double when, double here) {
    Seat& s = seats_[player];
    if (!s.looks.empty()) when = (std::max)(when, s.looks.back().first);
    s.looks.push_back(std::make_pair(when, is));
    // Nothing is drawn as long ago as that.
    while (s.looks.size() > 1 && (s.looks[1].first < when - 5.0 || s.looks.size() > 64)) s.looks.pop_front();
    s.looked = (std::max)(s.looked, ours(s, when, here));
    return s.looked;
}

bool Bodies::drawn(int player, Tracks::Seen& at, PersonState& is) const {
    const auto it = seats_.find(player);
    if (it == seats_.end() || it->second.looks.empty() || !it->second.seen.drawn(Place::Of::Person, uint64_t(player), at)) return false;
    size_t i = it->second.looks.size() - 1;
    while (i > 0 && it->second.looks[i].first > at.at + 1.0e-6) --i;
    is = it->second.looks[i].second;
    return true;
}

bool Bodies::at(int player, Place& p, double& when) const {
    const auto it = seats_.find(player);
    if (it == seats_.end() || !it->second.any) return false;
    p = it->second.last;
    when = it->second.when;
    return true;
}

bool Saying::due(Place& p, float dt) {
    since_ += dt;
    // At nothing, or holding something that stands as it did.
    const bool holds = p.act == last_.act && p.with == last_.with &&
                       (p.act == Act::None || (p.act == Act::Guard && p.act_t > 1.0f) || (!runs(p.act) && std::fabs(p.act_t - last_.act_t) < 0.005f));
    float turned = 0.0f;                         // half of how far, as good as
    for (int k = 0; k < 4; ++k) turned = (std::max)(turned, std::fabs(p.rot[k] - last_.rot[k]));
    const bool same = p.on == last_.on && apart(p, last_) < 0.01f && turned < 0.002f && std::fabs(std::remainder(p.yaw - last_.yaw, 6.2831853f)) < 0.01f &&
                      std::fabs(p.pitch - last_.pitch) < 0.02f && p.crouched == last_.crouched && holds &&
                      p.swimming == last_.swimming && p.grounded == last_.grounded && p.stagger <= 0.0f;
    still_ = same ? still_ + dt : 0.0f;
    p.still = same && still_ > 0.05f;
    p.pace = 0;
    if (since_ < kPace[0] - 1.0e-4f || (still_ > kTail && since_ < 1.0f)) return false;
    since_ = 0.0f;
    last_ = p;
    return true;
}

void Voice::update(float dt) {
    if (dt <= 0.0f) return;
    here_ += double(dt);
    since_ += dt;
    if (since_ < kPace[0] - 1.0e-4f) return;
    if (have_look_ && tell && !(told_any_ && told_ == look_) && tell(look_, here_)) {
        told_ = look_;
        told_any_ = true;
    }
    Places out;
    out.when = here_;
    auto add = [&](Place p, Saying& saying) {
        if (!saying.due(p, since_)) return;
        as_sent(p);
        out.all.push_back(p);
    };
    if (have_me_) { Place p = me_; p.of = Place::Of::Person; add(p, saying_); }
    // She was there when the frame began, which is this much ago.
    if (have_hers_) { Place p = hers_; p.of = Place::Of::Vessel; p.ago = dt; add(p, saying_hers_); }
    for (const Place& l : logs_) { Place p = l; p.of = Place::Of::Log; p.ago = dt; add(p, saying_logs_[p.key]); }
    for (auto it = saying_logs_.begin(); it != saying_logs_.end();) {
        bool any = false;
        for (const Place& l : logs_) any = any || l.key == it->first;
        it = any ? std::next(it) : saying_logs_.erase(it);
    }
    if (say && !out.all.empty()) say(out);
    since_ = 0.0f;
}

}  // namespace server
}  // namespace engine
