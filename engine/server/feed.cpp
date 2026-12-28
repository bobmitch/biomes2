#include "engine/server/feed.h"

#include "engine/build/structures.h"
#include "engine/rocks/mining.h"
#include "engine/server/link.h"
#include "engine/trees/felling.h"

#include <algorithm>
#include <cmath>

namespace engine {
namespace server {

namespace {
float apart(const float a[2], const float b[2]) { return std::hypot(a[0] - b[0], a[1] - b[1]); }
const auto further = [](const auto& a, const auto& b) { return b < a; };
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
    if (it != t.owed[int(w)].end()) { it->second.force = it->second.force || force; return; }
    o.force = force;
    // One there is nothing left of goes at once: it is a word.
    const float far_off = o.placed ? apart(o.at, t.at) : 0.0f;
    o.due = t.now + (far_off > kNear ? double(kFarWait) : 0.0);
    t.owed[int(w)][key] = o;
    t.fresh.push_back(Turn(far_off, std::make_pair(int(w), key)));
}

// Everything there is, and everything they were told of that there is not.
void Feed::owe_all(Seat& t, What w) {
    std::vector<uint64_t> all;
    if (w != What::Drop) things(s_, w, all);                 // those as they come into sight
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
    // Logs and drops, against how they looked.
    for (int i = 0; i < 2; ++i) {
        const What w = i == 0 ? What::Log : What::Drop;
        std::unordered_map<uint64_t, uint32_t> now;
        if (w == What::Log) {
            s_.felling->logs(ids);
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

// Drops come into sight and go out of it as they and the player move.
void Feed::sight(Seat& t) {
    std::set<uint64_t>& known = t.known[int(What::Drop)];
    for (const Drops::Drop& d : s_.world->drops().drops()) {
        if (!Drops::lasting(d)) continue;
        const float at[2] = {d.pos[0], d.pos[2]}, far_off = apart(at, t.at);
        const bool knows = known.count(d.id) != 0;
        if (knows ? far_off > kOutOfSight : far_off <= kSight) {
            if (!t.owed[int(What::Drop)].count(d.id)) owe(t, What::Drop, d.id);
        }
    }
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
        const float* at = es[0].lying.pos;
        const float flat[2] = {at[0], at[2]};
        if (w == What::Drop && there && apart(flat, t.at) > kOutOfSight) there = false;
        if (there) ++tally.things;
    }
    if (!there) {
        if (!known.erase(key) && !o.force) return false;     // they never heard of it
        es.assign(1, Event());
        es[0].tell = Tell::Gone;
        es[0].what = w;
        es[0].key = key;
        ++tally.gone;
    } else known.insert(key);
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

void Feed::update(float dt, float play, bool at_once) {
    if (seats_.empty()) return;
    since_ += dt;
    if (since_ < kEvery && !at_once) return;
    const float t = since_;
    since_ = 0.0f;
    std::vector<std::pair<What, uint64_t> > changed;
    bool all[kKinds] = {};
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
            // A drop nobody has told them of is not theirs until they see it.
            if (c.first == What::Drop && !q.known[int(What::Drop)].count(c.second)) continue;
            owe(q, c.first, c.second);
        }
        sight(q);
        clock(s.first, q, t, play);
        send(s.first, q);
        marks(s.first, q, t);
        link_->flush(s.first);
    }
    digs_.clear();
}

}  // namespace server
}  // namespace engine
