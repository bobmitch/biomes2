#include "engine/server/feed.h"

#include "engine/build/raft.h"
#include "engine/build/structures.h"
#include "engine/rocks/mining.h"
#include "engine/server/link.h"
#include "engine/server/simulation.h"
#include "engine/trees/felling.h"

#include <algorithm>
#include <cmath>

namespace engine {
namespace server {

namespace {
float apart(const float a[2], const float b[2]) { return std::hypot(a[0] - b[0], a[1] - b[1]); }
const auto further = [](const auto& a, const auto& b) { return b < a; };
// Told of as they come into sight, not all there are.
bool in_sight_only(What w) { return w == What::Drop || w == What::Creature; }
}  // namespace

void Feed::join(int player) {
    Seat& t = seats_[player];
    t = Seat();
    if (where) where(player, t.at);
    // What was noted before there was anybody to tell is part of what they are owed.
    if (seats_.size() == 1) {
        std::vector<std::pair<What, uint64_t> > was;
        bool all[kKinds] = {};
        notice(was, all);
        digs_.clear();
    }
    for (int k = 0; k < kKinds; ++k) owe_all(t, What(k));
}

void Feed::restart() {
    era_ = (era_ + 1) % kCuts;
    for (auto& s : seats_) {
        for (int k = 0; k < kKinds; ++k) owe_all(s.second, What(k));
        s.second.clocked = s.second.ready = s.second.whole = false;
        s.second.mark_kind = 0;
        s.second.mark_from = 0;
    }
}

void Feed::amiss(int player, What w, uint64_t key) {
    const auto it = seats_.find(player);
    if (it == seats_.end() || w >= What::kCount || it->second.owed[int(w)].count(key)) return;
    if (it->second.complaints < 1.0f) return;
    it->second.complaints -= 1.0f;
    ++tally.amiss;
    owe(it->second, w, key, true);
}

size_t Feed::owed(int player) const {
    const auto it = seats_.find(player);
    size_t n = 0;
    if (it != seats_.end()) for (const auto& o : it->second.owed) n += o.size();
    return n;
}

void Feed::owe(Seat& t, What w, uint64_t key, bool force) {
    Owe o;
    o.placed = place_of(s_, w, key, o.at);
    const auto it = t.owed[int(w)].find(key);
    if (it != t.owed[int(w)].end()) {
        it->second.force = it->second.force || force;
        if (!o.placed) it->second.due = t.now;               // gone while it waited
        return;
    }
    o.force = force;
    // One there is nothing left of goes at once: it is a word.
    const float far_off = o.placed ? apart(o.at, t.at) : 0.0f;
    o.due = t.now + (far_off > kNear ? double(kFarWait) : 0.0);
    if (w == What::Creature && o.placed) {
        const auto h = t.hurt.find(key);
        if (h != t.hurt.end()) o.due = (std::max)(o.due, h->second + double(kHurtEvery));
    }
    t.owed[int(w)][key] = o;
    t.fresh.push_back(Turn(far_off, std::make_pair(int(w), key)));
}

// Everything there is, and everything they were told of that there is not.
void Feed::owe_all(Seat& t, What w) {
    std::vector<uint64_t> all;
    if (!in_sight_only(w)) things(s_, w, all);
    for (uint64_t k : all) owe(t, w, k);
    for (uint64_t k : t.known[int(w)]) owe(t, w, k, true);
}

// What has changed since last time, whoever is to be told of it.
void Feed::notice(std::vector<std::pair<What, uint64_t> >& changed, bool all[kKinds]) {
    std::vector<uint64_t> ids;
    auto taken = [&](What w, Touched& t) {
        if (t.take(ids)) all[int(w)] = true;
        for (uint64_t k : ids) changed.push_back(std::make_pair(w, k));
    };
    if (s_.world->take_digs(digs_)) all[int(What::Brick)] = true;
    if (s_.builds) taken(What::Piece, s_.builds->touched());
    taken(What::Tree, s_.felling->touched());
    taken(What::Ore, s_.mining->touched());
    taken(What::Plant, s_.world->forage().touched());
    // Logs, drops, creatures, people and vessels, against how they looked.
    for (int i = 0; i < 5; ++i) {
        const What w = i == 0 ? What::Log : i == 1 ? What::Drop : i == 2 ? What::Creature : i == 3 ? What::Person : What::Vessel;
        std::unordered_map<uint64_t, uint32_t> now;
        if (w == What::Log) {
            s_.felling->logs(ids);
            for (uint64_t k : ids) now[k] = mark(s_, w, k);
        } else if (w == What::Creature) {
            Event e;
            if (s_.creatures) for (const mobs::Mob& m : s_.creatures->live()) if (read(s_, m, e)) now[m.serial] = mark(e);
        } else if (w == What::Person || w == What::Vessel) {
            things(s_, w, ids);
            for (uint64_t k : ids) now[k] = mark(s_, w, k);
        } else {
            Event e;
            for (const Drops::Drop& d : s_.world->drops().drops()) if (read(s_, d, e)) now[d.id] = mark(e);
        }
        for (const auto& n : now) {
            const auto was = seen_[i].find(n.first);
            if (was == seen_[i].end() || was->second != n.second) changed.push_back(std::make_pair(w, n.first));
        }
        for (const auto& o : seen_[i]) if (!now.count(o.first)) changed.push_back(std::make_pair(w, o.first));
        seen_[i].swap(now);
    }
}

// The digs since last time, in their order: as digs, or for ground this player has
// not had yet as the bricks they left.
void Feed::digs(int player, Seat& t) {
    auto& owed = t.owed[int(What::Brick)];
    for (const GameWorld::DigOp& d : digs_) {
        const float r = d.radius + kEditBand + kEditVoxel;
        const float lo[3] = {d.at[0] - r, d.at[1] - r, d.at[2] - r}, hi[3] = {d.at[0] + r, d.at[1] + r, d.at[2] + r};
        std::vector<BrickKey> in;
        s_.world->edits().bricks_in_box(lo, hi, in);
        bool same = true;
        for (const BrickKey& k : in) same = same && !owed.count(brick_number(k));
        if (!same) {
            ++tally.dig_as_bricks;
            for (const BrickKey& k : in) owe(t, What::Brick, brick_number(k));
            continue;
        }
        Event e;
        e.tell = Tell::Dig;
        for (int k = 0; k < 3; ++k) e.dig.at[k] = d.at[k];
        e.dig.radius = d.radius;
        e.dig.fill = d.strength > 0.0f;
        e.dig.material = d.material;
        link_->post(player, e);
        t.purse -= float(event_bytes(e));
        ++tally.digs;
        for (const BrickKey& k : in) t.known[int(What::Brick)].insert(brick_number(k));
    }
}

// Drops and creatures come into sight and go out of it as they and the player move.
void Feed::sight(Seat& t) {
    auto look = [&](What w, uint64_t key, const float pos[3]) {
        const float at[2] = {pos[0], pos[2]}, far_off = apart(at, t.at);
        const bool knows = t.known[int(w)].count(key) != 0;
        if ((knows ? far_off > kOutOfSight : far_off <= kSight) && !t.owed[int(w)].count(key)) owe(t, w, key);
    };
    for (const Drops::Drop& d : s_.world->drops().drops()) if (Drops::lasting(d)) look(What::Drop, d.id, d.pos);
    if (s_.creatures) for (const mobs::Mob& m : s_.creatures->live()) look(What::Creature, m.serial, m.pos);
}

ClockState Feed::now(float rate) const {
    ClockState c;
    c.game_s = s_.world->game_time();
    c.play_s = (std::max)(0.0, s_.world->weather_time());
    c.rate = rate;
    const Weather::Dial d = s_.world->weather().dial();
    c.start = d.start;
    c.storm = d.storm;
    c.wind = d.wind;
    c.heading = d.heading;
    c.swell = d.swell;
    c.rain = s_.world->rain_override();
    return c;
}

// Theirs runs by itself. It is set when it would have come out wrong by a quarter of
// a second -- a night slept, a dial turned, a pause -- and every ten seconds.
void Feed::clock(int player, Seat& t, float dt, float rate) {
    const ClockState c = now(rate);
    const ClockState& p = t.clock;
    t.since_clock += dt;
    const double run = p.rate > 0.0f ? double(t.since_clock) : 0.0;
    const bool right = t.clocked && p.rate == c.rate && p.start == c.start && p.storm == c.storm && p.wind == c.wind &&
                       p.heading == c.heading && p.swell == c.swell && p.rain == c.rain &&
                       std::fabs(c.game_s - (p.game_s + run * double(p.rate))) <= 0.25 * double((std::max)(1.0f, p.rate)) &&
                       std::fabs(c.play_s - (p.play_s + run)) <= 0.25;
    if (right && t.since_clock < 10.0f) return;
    Event e;
    e.tell = Tell::Clock;
    e.clock = c;
    link_->post(player, e);
    ++tally.clocks;
    t.clock = c;
    t.clocked = true;
    t.since_clock = 0.0f;
}

bool Feed::send_one(int player, Seat& t, What w, uint64_t key) {
    // A fire before what cooks over it: how far that has got is only counted on from
    // where it stands if the fire is there.
    if (w == What::Piece) {
        const build::Placed* p = s_.builds->find(uint32_t(key));
        const build::PieceTable& all = *s_.builds->table();
        std::vector<uint64_t> fires;
        if (p && all[int(p->type)].cooks())
            for (const auto& o : t.owed[int(w)]) {
                const build::Placed* f = s_.builds->find(uint32_t(o.first));
                if (f && all[int(f->type)].fuelled() && std::hypot(f->pos[0] - p->pos[0], f->pos[2] - p->pos[2]) < 4.0f) fires.push_back(o.first);
            }
        for (uint64_t f : fires) send_one(player, t, w, f);
    }
    const Owe o = t.owed[int(w)][key];
    t.owed[int(w)].erase(key);
    std::set<uint64_t>& known = t.known[int(w)];
    std::vector<Event> es(1);
    bool there = false;
    if (w == What::Brick) {
        const Brick* b = s_.world->edits().find(brick_at(key));
        there = b != nullptr;
        if (there) { brick_parts(key, *b, es); ++tally.bricks; }
    } else {
        there = read(s_, w, key, es[0]);
        // Out of their sight it is nothing to them, whatever it does.
        const float* at = w == What::Creature ? es[0].creature.pos : es[0].lying.pos;
        const float flat[2] = {at[0], at[2]};
        if (in_sight_only(w) && there && apart(flat, t.at) > kOutOfSight) there = false;
        if (w == What::Creature) t.hurt[key] = t.now;
        if (there) ++tally.things;
    }
    if (!there) {
        if (!known.erase(key) && !o.force) return false;     // they never heard of it
        es.assign(1, Event());
        es[0].tell = Tell::Gone;
        es[0].what = w;
        es[0].key = key;
        es[0].died = w == What::Creature && s_.creatures && s_.creatures->was_killed(key);
        if (w == What::Creature) t.hurt.erase(key);
        ++tally.gone;
    } else known.insert(key);
    if (moves(w)) {
        es[0].when = w == What::Person && there ? s_.looks->all[int(key)].when : stamp(w);
        const auto k = walkers_.find(Which(int(place_of_kind(w)), key));
        es[0].cuts = uint8_t((era_ + (k != walkers_.end() ? k->second.cuts : 0)) % kCuts);
        // One of a line of moments like the rest, so of the machine's that has them.
        Place p;
        double t = 0.0;
        if (w == What::Log && there && es[0].log.held != 0 && bodies.log_at(key, p, t)) {
            for (int k = 0; k < 3; ++k) es[0].log.pos[k] = p.pos[k];
            for (int k = 0; k < 4; ++k) es[0].log.rot[k] = p.rot[k];
            es[0].when = t;
        }
        if (w == What::Vessel && there && steered(key, p, t)) {
            es[0].vessel.at[0] = p.pos[0];
            es[0].vessel.at[1] = p.pos[2];
            es[0].vessel.yaw = p.yaw;
            es[0].vessel.ladder = p.with;
            es[0].when = t;
        }
    }
    for (const Event& e : es) {
        t.purse -= float(event_bytes(e));
        link_->post(player, e);
    }
    return true;
}

void Feed::send(int player, Seat& t) {
    size_t left = 0;
    for (const auto& o : t.owed) left += o.size();
    if (left) {
        if (apart(t.at, t.sorted_at) > 16.0f) {
            t.order.clear();
            t.fresh.clear();
            for (int k = 0; k < kKinds; ++k)
                for (const auto& o : t.owed[k])
                    t.order.push_back(Turn(o.second.placed ? apart(o.second.at, t.at) : 0.0f, std::make_pair(k, o.first)));
            std::sort(t.order.begin(), t.order.end(), further);
            t.sorted_at[0] = t.at[0];
            t.sorted_at[1] = t.at[1];
        }
        if (!t.fresh.empty()) {
            std::sort(t.fresh.begin(), t.fresh.end(), further);
            const std::ptrdiff_t had = std::ptrdiff_t(t.order.size());
            t.order.insert(t.order.end(), t.fresh.begin(), t.fresh.end());
            std::inplace_merge(t.order.begin(), t.order.begin() + had, t.order.end(), further);
            t.fresh.clear();
        }
        const size_t on_its_way = link_->backlog(player);
        float room = on_its_way >= window ? 0.0f : float(window - on_its_way);
        std::vector<Turn> later;
        while (!t.order.empty() && t.purse > 0.0f && room > 0.0f) {
            const Turn n = t.order.back();
            t.order.pop_back();
            const auto it = t.owed[n.second.first].find(n.second.second);
            if (it == t.owed[n.second.first].end()) continue;
            // It may be about to change again; those coming to the place for the
            // first time have it now.
            if (it->second.due > t.now && t.whole) { later.push_back(n); continue; }
            const float had = t.purse;
            send_one(player, t, What(n.second.first), n.second.second);
            room -= had - t.purse;
        }
        t.order.insert(t.order.end(), later.rbegin(), later.rend());
    }
    if (t.whole) return;
    // Is what is round them all with them?
    bool round = true, all = true;
    for (int k = 0; k < kKinds; ++k)
        for (const auto& o : t.owed[k]) {
            all = false;
            if (!o.second.placed || apart(o.second.at, t.at) <= kRound) round = false;
        }
    if ((round && !t.ready) || (all && !t.whole)) {
        Event e;
        e.tell = Tell::Ready;
        e.whole = all;
        link_->post(player, e);
        t.ready = true;
        t.whole = all;
    }
}

// A stretch of what they have been told of, with a mark of each as it is now. All that
// was posted before this is with them when they read it, and nothing after, so what
// they have then is what is marked; a thing they are still owed is not to be judged.
void Feed::marks(int player, Seat& t, float dt) {
    if ((t.marked += dt) < marks_every || !t.whole) return;
    t.marked = 0.0f;
    // A kind they know nothing of has a stretch too: they may have what they should not.
    const What w = What(t.mark_kind);
    const std::set<uint64_t>& known = t.known[t.mark_kind];
    const size_t most = w == What::Brick ? 16 : kMaxMarks;
    Event e;
    e.tell = Tell::Marks;
    e.what = w;
    e.key = t.mark_from;
    const uint64_t end = w == What::Brick || w == What::Log || w == What::Ore ? ~0ull : 0xFFFFFFFFull;
    e.last = end;
    for (auto it = known.lower_bound(t.mark_from); it != known.end(); ++it) {
        if (e.marks.size() >= most) { e.last = *it - 1; break; }
        const uint32_t m = t.owed[t.mark_kind].count(*it) ? 0 : mark(s_, w, *it);
        e.marks.push_back(std::make_pair(*it, m));
    }
    link_->post(player, e);
    t.purse -= float(event_bytes(e));
    ++tally.marks;
    if (e.last == end) {
        t.mark_kind = (t.mark_kind + 1) % kKinds;
        t.mark_from = 0;
    } else t.mark_from = e.last + 1;
}

// --- places -----------------------------------------------------------------------

double Feed::stamp(What w) const {
    if (w == What::Vessel && s_.vessels) return s_.vessels->stepped + beats_[2].off;
    if (!s_.sim || w == What::Person) return time_;
    return w == What::Creature ? s_.sim->stepped + beats_[0].off : s_.sim->bodies_stepped + beats_[1].off;
}

// The steps' own clocks, laid on this one. The two run alike, so how far apart they are
// is found once and kept, and one step is always a step after the last: a frame's time
// is not when anything in it was where it is. Found again where they have come apart,
// time having been dropped or one of them having stood.
void Feed::beat() {
    const double now[3] = {s_.sim ? s_.sim->stepped : 0.0, s_.sim ? s_.sim->bodies_stepped : 0.0, s_.vessels ? s_.vessels->stepped : 0.0};
    for (int i = 0; i < 3; ++i) {
        Beat& b = beats_[i];
        if (now[i] == b.was || std::fabs(time_ - now[i] - b.off) > 0.1) b.off = time_ - now[i];
        b.was = now[i];
    }
}

bool Feed::steered(uint64_t key, Place& p, double& t) const {
    const build::Raft* r = s_.vessels ? s_.vessels->find(uint32_t(key)) : nullptr;
    return r && r->helm != 0 && bodies.vessel_at(r->id, p, t);
}

void Feed::mover(const Place& p, double t) {
    Mover m;
    m.p = p;
    m.t = t;
    float at[3] = {p.pos[0], p.pos[1], p.pos[2]};
    bodies.world(p, at);
    m.at[0] = at[0];
    m.at[1] = at[2];
    movers_.push_back(m);
}

// Everything that is on the move or has only just stopped, and whether it got where it
// is by going there.
void Feed::walk(float dt) {
    movers_.clear();
    for (auto& w : walkers_) w.second.here = false;
    auto step = [&](Place p, double t, bool moving, float over, float up, float give = 0.5f) {
        const auto had = walkers_.find(Which(int(p.of), p.key));
        const bool fresh = had == walkers_.end();
        Walker& w = fresh ? walkers_[Which(int(p.of), p.key)] : had->second;
        t = fresh ? t : (std::max)(t, w.t);
        const float took = float(t - w.t);
        // Onto a vessel or off her is no way that can be measured, and is no jump.
        if (!fresh && p.on == w.on && (std::hypot(p.pos[0] - w.pos[0], p.pos[2] - w.pos[2]) > give + over * took || std::fabs(p.pos[1] - w.pos[1]) > give + up * took))
            w.cuts = (w.cuts + 1) % kCuts;
        w.on = p.on;
        w.quiet = moving ? 0.0f : fresh ? kTail : w.quiet + dt;
        w.t = t;
        w.here = true;
        for (int k = 0; k < 3; ++k) w.pos[k] = p.pos[k];
        if (!moving && w.quiet >= kTail) return;
        p.cuts = (p.cuts + w.cuts + era_) % kCuts;
        p.still = !moving;
        mover(p, t);
    };
    Place p;
    bool moving = false;
    if (s_.creatures) for (const mobs::Mob& m : s_.creatures->live()) if (place_now(s_, What::Creature, m.serial, p, moving)) step(p, stamp(What::Creature), moving, 20.0f, 80.0f);
    std::vector<uint64_t> logs;
    s_.felling->logs(logs);
    // Logs as vessels, below: one that is held is where that machine says.
    for (uint64_t k : logs) {
        double t = 0.0;
        if (bodies.log_at(k, p, t)) {
            p.of = Place::Of::Log;
            p.key = k;
            p.cuts = 0;
            const bool still = p.still;
            step(p, t, true, 40.0f, 80.0f, 4.0f);
            movers_.back().p.still = still;
        } else if (place_now(s_, What::Log, k, p, moving)) step(p, stamp(What::Log), moving, 40.0f, 80.0f, 4.0f);
    }
    for (const Drops::Drop& d : s_.world->drops().drops()) {
        if (!Drops::lasting(d) || (!d.flying && !d.pulled && !walkers_.count(Which(int(Place::Of::Drop), d.id)))) continue;
        if (place_now(s_, What::Drop, d.id, p, moving)) step(p, stamp(What::Drop), moving, 40.0f, 60.0f);
    }
    // Vessels: those another machine moves where it says they are, the rest where they are here.
    // Changing hands one may come a few metres off where it was, and is still going there.
    if (s_.vessels)
        for (const build::Raft& r : s_.vessels->list()) {
            double t = 0.0;
            if (r.helm != 0 && bodies.vessel_at(r.id, p, t)) {
                p.of = Place::Of::Vessel;
                p.key = r.id;
                p.cuts = 0;
                const bool still = p.still;
                step(p, t, true, 40.0f, 1.0e3f, 6.0f);
                movers_.back().p.still = still;
            } else if (place_now(s_, What::Vessel, r.id, p, moving)) {
                p.speed = std::hypot(r.vel[0], r.vel[1]);
                step(p, stamp(What::Vessel), moving, 40.0f, 1.0e3f, 6.0f);
            }
        }
    // People: those here say it as those elsewhere do.
    std::vector<Place> here;
    if (people) people(here);
    for (Place& q : here) {
        const bool put = jumped_.erase(int(q.key)) != 0;
        if (put) {
            Walker& w = walkers_[Which(int(q.of), q.key)];
            w.cuts = (w.cuts + 1) % kCuts;
            for (int k = 0; k < 3; ++k) w.pos[k] = q.pos[k];   // or it would be counted twice
            w.on = q.on;
            saying_[int(q.key)] = Saying();                     // said now, whenever it was last
        }
        const double t = time_ - double(q.ago);
        if (saying_[int(q.key)].due(q, dt)) { const bool still = q.still; step(q, t, true, Bodies::kFastest, Bodies::kFalling); movers_.back().p.still = still; }
        else walkers_[Which(int(q.of), q.key)].here = true;
    }
    for (const auto& s : seats_) {
        double t = 0.0;
        if (bodies.at(s.first, p, t)) mover(p, t);
    }
    for (auto it = walkers_.begin(); it != walkers_.end();) it = it->second.here ? std::next(it) : walkers_.erase(it);
}

void Feed::places(int player, Seat& t, float dt) {
    t.breath = (std::min)(places_rate * 0.1f, t.breath + places_rate * dt);
    struct Turn { int urge; float far_off; const Mover* m; int pace; };
    std::vector<Turn> go;
    for (const Mover& m : movers_) {
        const Place& p = m.p;
        const bool person = p.of == Place::Of::Person, vessel = p.of == Place::Of::Vessel;
        if (person && p.key == uint64_t(player)) continue;
        // Nor of the vessel they steer, which is where they say it is.
        const build::Raft* r = vessel ? s_.vessels->find(uint32_t(p.key)) : nullptr;
        if (r && r->helm == player) continue;
        TreeFelling::LogState l;
        if (p.of == Place::Of::Log && s_.felling->log_state(p.key, l) && l.held == player) continue;
        const What w = vessel ? What::Vessel : p.of == Place::Of::Log ? What::Log : p.of == Place::Of::Drop ? What::Drop : What::Creature;
        if (!person && !t.known[int(w)].count(p.key)) continue;
        const float far_off = apart(m.at, t.at);
        const bool blow = p.blow && p.at == player;
        const int pace = person || vessel ? (far_off <= kSeen ? 0 : far_off <= 2.0f * kSeen ? 1 : 3) : far_off <= kClose || blow ? 0 : far_off <= 2.0f * kClose ? 1 : 2;
        const auto s = t.said.find(Which(int(p.of), p.key));
        if (s != t.said.end() && m.t <= s->second.of + 1.0e-4) continue;             // nothing new of it
        const float since = s == t.said.end() ? 10.0f * kPace[pace] : float(t.now - s->second.at);
        if (since < kPace[pace] - 0.5f * kEvery) continue;
        // In fifths: what has waited about as long goes by who is nearest.
        go.push_back({int(5.0f * since / kPace[pace] * (blow ? 4.0f : person || vessel ? 2.0f : 1.0f) + 0.5f), far_off, &m, pace});
    }
    if (go.empty()) return;
    std::sort(go.begin(), go.end(), [](const Turn& a, const Turn& b) { return a.urge != b.urge ? a.urge > b.urge : a.far_off < b.far_off; });
    Places out;
    out.when = time_;
    for (const Turn& g : go) {
        Place p = g.m->p;
        p.pace = g.pace;
        p.ago = float(time_ - g.m->t);
        as_sent(p);
        const size_t n = place_bytes(p);
        if (n == 0) continue;
        if (t.breath < float(n)) { ++tally.held_back; continue; }
        t.breath -= float(n);
        t.purse -= float(n);
        t.said[Which(int(p.of), p.key)] = {g.m->t, t.now};
        out.all.push_back(p);
        ++tally.places;
    }
    if (t.said.size() > 512)
        for (auto it = t.said.begin(); it != t.said.end();) it = t.now - it->second.at > 5.0 ? t.said.erase(it) : std::next(it);
    link_->cast(player, false, out);
}

void Feed::update(float dt, float play, bool at_once) {
    time_ += double(dt);
    if (seats_.empty()) return;
    bodies.run(time_);
    since_ += dt;
    for (auto& s : seats_) s.second.complaints = (std::min)(kComplaints, s.second.complaints + 0.25f * kComplaints * dt);
    if (since_ < kEvery && !at_once) return;
    const float t = since_;
    since_ = 0.0f;
    std::vector<std::pair<What, uint64_t> > changed;
    bool all[kKinds] = {};
    beat();
    std::vector<Simulation::Bursting> bursting;
    if (s_.sim) bursting = s_.sim->take_bursting();
    walk(t);
    notice(changed, all);
    for (auto& s : seats_) {
        Seat& q = s.second;
        if (where) where(s.first, q.at);
        // A second's worth may be saved up, for what comes all at once.
        q.purse = (std::min)(rate, q.purse + rate * t);
        q.now += double(t);
        for (int k = 0; k < kKinds; ++k) if (all[k]) owe_all(q, What(k));
        digs(s.first, q);
        for (const auto& c : changed) {
            // One nobody has told them of is not theirs until they see it.
            if (in_sight_only(c.first) && !q.known[int(c.first)].count(c.second)) continue;
            owe(q, c.first, c.second);
        }
        sight(q);
        places(s.first, q, t);
        clock(s.first, q, t, play);
        send(s.first, q);
        // After the word that it died, which is in what was just sent.
        for (const Simulation::Bursting& b : bursting) {
            Event e;
            e.tell = Tell::Burst;
            e.key = b.serial;
            e.when = (std::max)(0.0, b.at + beats_[1].off);
            link_->post(s.first, e);
            q.purse -= float(event_bytes(e));
        }
        marks(s.first, q, t);
        link_->flush(s.first);
    }
    digs_.clear();
}

}  // namespace server
}  // namespace engine
