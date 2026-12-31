#include "engine/server/picture.h"

#include "engine/mobs/combat.h"
#include "engine/player/items.h"
#include "engine/world/game_world.h"

#include <algorithm>
#include <cmath>

namespace engine {
namespace server {

namespace {
const float kFall = 9.81f;

// Seen this long after it landed, on whatever account, a blow is nobody's to judge.
const double kSeenLanding = 0.3;

// Whether `p` is where a body that was at `was` could have gone, as fast as anything does.
void velocity(const float was[3], const float p[3], float dt, bool cut, float v[3]) {
    for (int k = 0; k < 3; ++k) v[k] = cut || dt <= 1.0e-5f ? 0.0f : (p[k] - was[k]) / dt;
}
void turn(const float q[4], const float v[3], float out[3]) {
    const float u[3] = {2.0f * (q[1] * v[2] - q[2] * v[1]), 2.0f * (q[2] * v[0] - q[0] * v[2]), 2.0f * (q[0] * v[1] - q[1] * v[0])};
    out[0] = v[0] + q[3] * u[0] + q[1] * u[2] - q[2] * u[1];
    out[1] = v[1] + q[3] * u[1] + q[2] * u[0] - q[0] * u[2];
    out[2] = v[2] + q[3] * u[2] + q[0] * u[1] - q[1] * u[0];
}
TreeFelling::LogState log_of(const Event& e) {
    TreeFelling::LogState s;
    s.key = e.key;
    s.tree = e.log.tree;
    s.model = uint32_t(e.log.model);
    s.scale = e.log.scale;
    s.stage = e.log.stage;
    s.crowned = e.log.crowned;
    s.moving = e.log.moving;
    s.held = e.log.held;
    s.lo = e.log.lo;
    s.hi = e.log.hi;
    s.health = e.log.health;
    for (int k = 0; k < 3; ++k) s.pos[k] = e.log.pos[k];
    for (int k = 0; k < 4; ++k) s.rot[k] = e.log.rot[k];
    return s;
}
}  // namespace

void Picture::clear() {
    const Stores s = s_;
    const Mirror* m = m_;
    const std::function<float(const std::string&)> r = reach;
    const auto o = ours;
    const player::DropTuning tune = drops.tuning();
    *this = Picture();
    s_ = s;
    m_ = m;
    reach = r;
    ours = o;
    drops.set_tuning(tune);
}

const Picture::Body* Picture::body(uint64_t serial) const {
    for (size_t i = 0; i < mobs_.size(); ++i) if (mobs_[i].serial == serial) return &bodies_[i];
    return nullptr;
}

void Picture::update(float dt, float t) {
    if (!m_) return;
    creatures(dt);
    persons(dt);
    felled(dt, t);
    lying(dt);
}

void Picture::creatures(float dt) {
    const mobs::CreatureTable* table = s_.creatures ? s_.creatures->table() : nullptr;
    mobs_.clear();
    bodies_.clear();
    suffering_.clear();
    for (auto& q : shown_) q.second.seen = false;
    if (!table) { shown_.clear(); return; }
    const Tracks& T = m_->tracks;
    for (const Tracks::Key& k : T.all()) {
        Tracks::Seen at;
        if (k.first != int(Place::Of::Creature) || !T.drawn(Place::Of::Creature, k.second, at)) continue;
        const Event* e = m_->as_of(What::Creature, k.second, at.at);
        if (!e || e->creature.kind < 0 || size_t(e->creature.kind) >= table->kinds.size()) continue;
        const CreatureState& c = e->creature;
        const mobs::CreatureKind& K = table->kinds[size_t(c.kind)];
        const bool fresh = shown_.find(k.second) == shown_.end();
        Shown& was = shown_[k.second];
        mobs::Mob m;
        m.serial = k.second;
        m.id = c.id;
        m.kind = c.kind;
        m.stars = c.stars;
        m.health = c.health;
        m.anim = at.p.still ? c.anim : at.p.anim;
        m.moving = !at.p.still;
        for (int i = 0; i < 3; ++i) m.pos[i] = m.lay_pos[i] = at.p.pos[i];
        m.yaw = m.lay_yaw = at.p.yaw;
        Body b;
        b.speed = at.p.speed;
        b.grounded = at.p.grounded;
        b.swimming = at.p.swimming;
        if (at.cut && !fresh) ++was.cuts;
        b.cuts = was.cuts;
        // Nothing moves while no time passes, and it was going as fast as it was.
        if (dt > 0.0f) velocity(was.at, m.pos, dt, fresh || at.cut, was.vel);
        b.vertical = b.grounded && !b.swimming ? 0.0f : was.vel[1];
        if (at.p.stagger > 0.0f) {
            b.stagger = (std::max)(0.0f, (std::min)(1.0f, 1.0f - at.p.stagger / (std::max)(0.05f, K.stagger_s)));
            b.fore = at.p.fore;
        }
        b.staggered = b.stagger >= 0.0f && !was.staggers;
        // One long landed is over, whatever was last said of it.
        b.blow = at.p.blow && b.stagger < 0.0f && at.p.lands > -mobs::Combat::kTold;
        b.lands = at.p.lands;
        b.at = at.p.at;
        if (b.blow && b.lands > 0.0f) {
            const double when = at.at + double(b.lands);
            b.began = std::fabs(when - was.lands_at) > 0.1;
            was.lands_at = when;
            if (b.began) {
                was.due = true;
                was.yaw0 = m.yaw;
                for (int i = 0; i < 3; ++i) was.from[i] = m.pos[i];
            }
        } else if (was.due && at.at >= was.lands_at) {
            was.due = false;
            b.landed = b.blow && at.at - was.lands_at < kSeenLanding;
            // Between the last word of it winding up and the next it may have been thrown
            // off balance, and never have landed: that is in the next.
            Place q;
            double then = 0.0;
            if (b.landed && T.next(Place::Of::Creature, k.second, q, then) && !q.blow && then - was.lands_at < 0.9 * double(mobs::Combat::kTold))
                b.landed = q.stagger > 0.0f && then - double(K.stagger_s - q.stagger) > was.lands_at - 0.02;
        }
        b.yaw0 = was.yaw0;
        for (int i = 0; i < 3; ++i) b.from[i] = was.from[i];
        const bool hurts = c.bleeding || c.burning;
        b.flinched = !fresh && !hurts && c.health < was.health - 1.0e-3f && b.stagger < 0.0f && !b.blow;
        was.health = c.health;
        was.staggers = b.stagger >= 0.0f;
        for (int i = 0; i < 3; ++i) was.at[i] = m.pos[i];
        was.mob = m;
        was.seen = true;
        if (hurts) {
            mobs::Suffering q;
            q.serial = m.serial;
            q.a.left[kBleeding] = c.bleeding ? 1.0f : 0.0f;
            q.a.left[kBurning] = c.burning ? 1.0f : 0.0f;
            suffering_[m.id] = q;
        }
        mobs_.push_back(m);
        bodies_.push_back(b);
    }
    // Gone from the picture: dead, or out of sight.
    for (auto it = shown_.begin(); it != shown_.end();) {
        if (it->second.seen) { ++it; continue; }
        if (T.died(Place::Of::Creature, it->first)) {
            Death d;
            d.dead = it->second.mob;
            for (int k = 0; k < 3; ++k) d.vel[k] = it->second.vel[k];
            deaths_.push_back(d);
        }
        it = shown_.erase(it);
    }
}

void Picture::persons(float dt) {
    people.begin();
    if (s_.items)
        for (const Tracks::Key& k : m_->tracks.all()) {
            Tracks::Seen at;
            if (k.first != int(Place::Of::Person) || !m_->tracks.drawn(Place::Of::Person, k.second, at)) continue;
            // Nobody is drawn before it is known who.
            const Event* e = m_->as_of(What::Person, k.second, at.at);
            if (e) people.see(int(k.second), at.p, at.at, at.cut, e->person, *s_.items, dt);
        }
    people.end();
}

float act_length(const player::ItemTable& items, Act a, int with) {
    const bool has = items.valid(with);
    switch (a) {
    case Act::Swing: { const player::ToolStats& t = has ? items[with].tool : items.tuning.fist; return t.impact_s + t.recover_s; }
    case Act::Dodge: return with >= 0 && size_t(with) < items.tuning.loads.size() ? items.tuning.loads[size_t(with)].dodge.time_s : 0.0f;
    case Act::Thrown: return has ? items[with].thrown.recover_s : 0.0f;
    case Act::Loosed: return has ? items[with].bow.recover_s : 0.0f;
    case Act::Flinch: return 0.5f;
    default: return 1.0e9f;
    }
}

void People::begin() {
    all_.clear();
    for (auto& s : shown_) s.second.seen = false;
}

void People::end() {
    for (auto it = shown_.begin(); it != shown_.end();) {
        if (it->second.seen) { ++it; continue; }
        gone_[it->first] = it->second.cuts + 1;
        it = shown_.erase(it);
    }
}

void People::see(int id, const Place& at, double when, bool cut, const PersonState& is, const player::ItemTable& items, float dt) {
    if (!is.there) return;
    const bool fresh = shown_.find(id) == shown_.end();
    Shown& was = shown_[id];
    if (fresh) was.cuts = gone_[id];                          // another body than the one that went
    Person p;
    p.id = id;
    p.is = is;
    for (int k = 0; k < 3; ++k) p.at[k] = at.pos[k];
    p.yaw = at.yaw;
    p.pitch = at.pitch;
    p.speed = at.speed;
    p.grounded = at.grounded;
    p.swimming = at.swimming;
    p.crouched = at.crouched;
    // Further than anybody goes in the time: put there, whoever forgot to say so.
    p.on = at.on;
    for (int k = 0; k < 3; ++k) p.on_at[k] = at.pos[k];
    p.on_yaw = at.yaw;
    const bool other = at.on != was.on;                       // from one ground to another there is no measuring
    was.on = at.on;
    const float gone = other ? 0.0f : std::hypot(at.pos[0] - was.at[0], at.pos[2] - was.at[2]);
    cut = !fresh && (cut || gone > 2.0f + 30.0f * dt);
    if (cut) ++was.cuts;
    p.cuts = was.cuts;
    if (dt > 0.0f) { float v[3]; velocity(was.at, p.at, dt, fresh || cut || other, v); was.vertical = v[1]; }
    p.vertical = p.grounded && !p.swimming ? 0.0f : was.vertical;
    if (at.stagger > 0.0f) {
        p.stagger = (std::max)(0.0f, (std::min)(1.0f, 1.0f - at.stagger / (std::max)(0.05f, items.tuning.poise.stagger_s)));
        p.fore = at.fore;
    }
    p.staggered = p.stagger >= 0.0f && !was.staggers;
    // A stagger ends whatever they were at.
    if (p.stagger < 0.0f && at.act != Act::None && at.act_t < act_length(items, at.act, at.with)) {
        p.act = at.act;
        p.act_t = at.act_t;
        p.with = at.with;
    }
    if (runs(p.act)) {
        const double since = when - double(p.act_t);
        p.began = p.act != Act::Guard && (p.act != was.act || std::fabs(since - was.began) > 0.1);
        was.began = since;
    }
    if (p.act != Act::None) was.act = p.act;
    was.staggers = p.stagger >= 0.0f;
    for (int k = 0; k < 3; ++k) was.at[k] = p.at[k];
    was.seen = true;
    // Till they are put on her deck, where they were on it last.
    if (p.on != 0 && was.placed) for (int k = 0; k < 3; ++k) p.at[k] = was.world[k];
    all_.push_back(p);
}

void People::decks(const Deck& deck, float dt) {
    const float k = std::exp(-dt / 0.12f);
    for (size_t i = 0; i < all_.size();) {
        Person& p = all_[i];
        Shown& was = shown_[p.id];
        float to[3] = {p.on_at[0], p.on_at[1], p.on_at[2]}, bow = 0.0f;
        if (p.on != 0 && !(deck && deck(p.on, p.on_at, to, bow))) {
            all_.erase(all_.begin() + std::ptrdiff_t(i));
            continue;
        }
        const bool put = !was.placed || was.placed_cuts != p.cuts;
        for (float& o : was.off) o = put ? 0.0f : o * k;
        if (!put && p.on != was.stood) {
            float d = 0.0f;
            for (int c = 0; c < 3; ++c) { was.off[c] = was.world[c] - to[c]; d += was.off[c] * was.off[c]; }
            // Further than any of that can come to, they are somewhere else.
            if (d > 100.0f) { for (float& o : was.off) o = 0.0f; ++was.cuts; p.cuts = was.cuts; }
        }
        for (int c = 0; c < 3; ++c) p.at[c] = was.world[c] = to[c] + was.off[c];
        p.yaw = p.on_yaw + bow;
        was.stood = p.on;
        was.placed = true;
        was.placed_cuts = p.cuts;
        ++i;
    }
}

void Picture::felled(float dt, float t) {
    wood_.clear();
    wood_keys_.clear();
    falling_.clear();
    if (!s_.felling) return;
    TreeFelling& F = *s_.felling;
    const player::LogTuning& tune = F.tuning();
    // Somebody has struck a tree. Not what was only news to somebody who has just come.
    for (uint32_t id : F.take_hurt()) {
        const auto m = mine_.find(id);
        if (had_all_ && (m == mine_.end() || std::fabs(t - m->second) > 1.0f)) F.shake(id, t);
    }
    had_all_ = m_->whole();
    for (auto m = mine_.begin(); m != mine_.end();) m = std::fabs(t - m->second) > 5.0f ? mine_.erase(m) : std::next(m);
    F.look_stumps(wood_);
    wood_keys_.resize(wood_.size(), 0);
    for (auto& q : logs_) q.second.seen = false;
    const Tracks& T = m_->tracks;
    TreeGpuInstance g;
    // The halves there are of each tree, and what they are halves of: that it is gone may
    // be known here only after they are.
    std::unordered_map<uint32_t, std::vector<const Event*> > cut_from;
    for (const Tracks::Key& k : T.all()) {
        Tracks::Seen at;
        if (k.first != int(Place::Of::Log) || !T.drawn(Place::Of::Log, k.second, at)) continue;
        const Event* e = m_->as_of(What::Log, k.second, at.at);
        if (e && e->log.stage > 0) cut_from[e->log.tree].push_back(e);
    }
    auto cut_up = [&](const Event& e) {
        const auto h = cut_from.find(e.log.tree);
        if (h != cut_from.end())
            for (const Event* o : h->second)
                if (o->key > e.key && o->log.stage > e.log.stage && (std::min)(o->log.hi, e.log.hi) - (std::max)(o->log.lo, e.log.lo) > 0.05f) return true;
        return false;
    };
    for (const Tracks::Key& k : T.all()) {
        if (k.first != int(Place::Of::Log)) continue;
        Tracks::Seen at;
        const bool there = T.drawn(Place::Of::Log, k.second, at);
        // THE TREE GOES ON STANDING, crown and all, till it is seen to go: that it is no
        // tree any more is known here already.
        const Event* e = m_->as_of(What::Log, k.second, there ? at.at : -1.0e30);
        if (!e || (!there && !(e->log.crowned && T.coming(Place::Of::Log, k.second))) || cut_up(*e)) continue;
        TreeFelling::LogState s = log_of(*e);
        if (there) {
            for (int i = 0; i < 3; ++i) s.pos[i] = at.p.pos[i];
            for (int i = 0; i < 4; ++i) s.rot[i] = at.p.rot[i];
        }
        const bool fresh = logs_.find(k.second) == logs_.end();
        Wood& was = logs_[k.second];
        const bool own = there && ours && ours(k.second, s.pos, s.rot);
        const bool cut = there && at.cut && !fresh && !own;
        if (dt > 0.0f) velocity(was.s.pos, s.pos, dt, fresh || cut, was.vel);
        // By the time it was seen to take, which is not always the frame's.
        if (own && !fresh && dt > 1.0e-4f) {
            // By this machine's own clock.
            float d2 = 0.0f;
            for (int i = 0; i < 3; ++i) d2 += was.vel[i] * was.vel[i];
            if (d2 > 0.01f) {
                TreeFelling::Falling go;
                go.now = s;
                for (int i = 0; i < 3; ++i) go.pos[i] = was.s.pos[i];
                for (int i = 0; i < 4; ++i) go.rot[i] = was.s.rot[i];
                go.dt = dt;
                falling_.push_back(go);
            }
        } else if (there && !fresh && !cut && !at.p.still && at.at - was.at > 1.0e-4 && at.at - was.at < 0.25) {
            TreeFelling::Falling go;
            go.now = s;
            for (int i = 0; i < 3; ++i) go.pos[i] = was.s.pos[i];
            for (int i = 0; i < 4; ++i) go.rot[i] = was.s.rot[i];
            go.dt = float(at.at - was.at);
            falling_.push_back(go);
        }
        if (there) was.at = at.at;
        if (!fresh && s.health < was.health - 1.0e-3f) was.hit = t;
        if (was.crowned && !s.crowned) {
            // Its crown comes off where it is now, going on as that part of it was.
            std::vector<TreeFelling::Clump> off;
            F.crown_of(s, off);
            F.crown_down(s);
            for (const TreeFelling::Clump& c : off) {
                Clump q;
                q.c = c;
                float a[3], b[3];
                const float up[3] = {0.0f, 0.5f * (c.lo + c.hi) * c.scale, 0.0f};
                turn(was.s.rot, up, a);
                turn(s.rot, up, b);
                for (int i = 0; i < 3; ++i) {
                    const float v = dt > 1.0e-5f && !cut ? (s.pos[i] + b[i] - was.s.pos[i] - a[i]) / dt : 0.0f;
                    q.vel[i] = tune.debris_toss * (std::max)(-15.0f, (std::min)(15.0f, v));
                }
                F.crown_breaks(q.c.pos, q.c.r);
                clumps_.push_back(q);
            }
        }
        was.crowned = s.crowned;
        was.health = s.health;
        was.s = s;
        was.seen = true;
        if (!F.look(s, 1.0f, g)) continue;
        g.hit_time = was.hit;
        if (cut) g.prev_rot[3] = -2.0f;
        wood_.push_back(g);
        wood_keys_.resize(wood_.size(), 0);
        wood_keys_.back() = k.second;
    }
    for (auto it = logs_.begin(); it != logs_.end();) {
        if (it->second.seen) { ++it; continue; }
        // A half that has gone has come apart into firewood; a whole one, into halves.
        if (it->second.s.stage >= 1) { fading_.push_back({it->second.s, 1.0f}); F.comes_apart(it->second.s); }
        it = logs_.erase(it);
    }
    for (size_t i = 0; i < fading_.size();) {
        Fading& f = fading_[i];
        if ((f.left -= dt / TreeFelling::kBilletFade) <= 0.0f) { fading_.erase(fading_.begin() + std::ptrdiff_t(i)); continue; }
        if (F.look(f.s, f.left, g)) wood_.push_back(g);
        ++i;
    }
    for (size_t i = 0; i < clumps_.size();) {
        Clump& c = clumps_[i];
        c.age += dt;
        if (!c.down) {
            c.vel[1] -= kFall * dt;
            for (int k = 0; k < 3; ++k) c.c.pos[k] += c.vel[k] * dt;
            const float floor = s_.world->ground_below(c.c.pos[0], c.c.pos[2], c.c.pos[1] + 3.0f) + 0.7f * c.c.r;
            if (c.c.pos[1] <= floor) {
                // It lands, and is dragged to a stop.
                c.c.pos[1] = floor;
                c.vel[1] = 0.0f;
                const float slow = (std::max)(0.0f, 1.0f - 6.0f * dt);
                c.vel[0] *= slow;
                c.vel[2] *= slow;
                c.down = std::hypot(c.vel[0], c.vel[2]) < 0.2f;
            }
            c.down = c.down || c.age > TreeFelling::kDebrisAir;
        } else if ((c.still += dt) > tune.debris_rest_s) c.fade -= dt / (std::max)(0.05f, tune.debris_fade_s);
        if (c.fade <= 0.0f) { clumps_.erase(clumps_.begin() + std::ptrdiff_t(i)); continue; }
        TreeFelling::look(c.c, c.fade, g);
        wood_.push_back(g);
        ++i;
    }
    wood_keys_.resize(wood_.size(), 0);
}

void Picture::lying(float dt) {
    std::vector<Drops::Drop> all;
    if (!s_.items) return;
    const player::DropTuning& tune = drops.tuning();
    for (auto& q : lying_) q.second.seen = false;
    const Tracks& T = m_->tracks;
    for (const Tracks::Key& k : T.all()) {
        Tracks::Seen at;
        if (k.first != int(Place::Of::Drop) || !T.drawn(Place::Of::Drop, k.second, at)) continue;
        const Event* e = m_->as_of(What::Drop, k.second, at.at);
        if (!e) continue;
        const DropState& o = e->lying;
        const bool grave = o.shape == int(Drops::Shape::Grave);
        if (!grave && !s_.items->valid(o.item)) continue;
        const bool fresh = lying_.find(k.second) == lying_.end();
        Lying& was = lying_[k.second];
        Drops::Drop d;
        d.id = uint32_t(k.second);
        d.count = o.count;
        d.shape = Drops::Shape(o.shape);
        if (!grave) d.item = (*s_.items)[o.item].id;
        d.spawn_s = o.spawn_s;
        d.wear = o.wear;
        d.lit = o.lit;
        d.stuck = o.stuck;
        d.thrower = o.thrower;
        d.pulled = o.pulled;
        d.puller = o.puller;
        d.owner = o.owner;
        d.flying = o.flying;
        d.grounded = !o.flying;
        for (int i = 0; i < 3; ++i) d.pos[i] = at.p.pos[i];
        for (int i = 0; i < 4; ++i) d.rot[i] = at.p.rot[i];
        if (grave) {
            // Stone, as Drops::put has it.
            d.own_tint = true;
            d.tint[0] = d.tint[1] = 0.1789f;
            d.tint[2] = 0.1625f;
        }
        d.cut = at.cut && !fresh;
        for (int i = 0; i < 3; ++i) d.prev[i] = fresh || d.cut ? d.pos[i] : was.d.pos[i];
        if (dt > 0.0f) velocity(d.prev, d.pos, dt, fresh || d.cut, d.fly_v);
        else for (int i = 0; i < 3; ++i) d.fly_v[i] = was.d.fly_v[i];
        // One thrown POINT FIRST, for its streak.
        d.point = o.flying && !grave && (*s_.items)[o.item].thrown.has && (*s_.items)[o.item].thrown.point;
        d.swept = d.point && !fresh && dt > 0.0f;
        if (d.point || d.stuck) {
            const float along[3] = {0.0f, reach && !grave ? reach(d.item) : 0.0f, 0.0f};
            turn(d.rot, along, d.tip);
            for (int i = 0; i < 3; ++i) d.tip[i] += d.pos[i];
        }
        // New here, it pops up; more of it, it swells a little (Drops::add).
        if (fresh) was.pop = d.shape == Drops::Shape::Bundle && m_->whole() && !d.flying ? 0.0f : 1.0f;
        else if (d.count > was.d.count && d.shape == Drops::Shape::Bundle) was.pop = (std::min)(was.pop, 0.55f);
        was.pop = (std::min)(1.0f, was.pop + dt / Drops::kPopS);
        d.pop = was.pop;
        // On its way into a bag it shrinks, as Drops::pulls has it.
        if (!d.pulled) was.pulled_at = -1.0;
        else if (was.pulled_at < 0.0) was.pulled_at = at.at;
        if (d.pulled) {
            const float u = (std::min)(1.0f, float(at.at - was.pulled_at) / (tune.pull_s + 1.3f * tune.pull_s_per_m));
            d.shrink = 1.0f - (1.0f - tune.pull_shrink) * u * u;
        }
        was.d = d;
        was.seen = true;
        all.push_back(d);
    }
    const double now = m_->game_time();
    for (auto it = lying_.begin(); it != lying_.end();) {
        if (it->second.seen) { ++it; continue; }
        // One that has lain its time fades; what was taken, or joined to another, is gone.
        const Drops::Drop& d = it->second.d;
        if (!d.flying && !d.pulled && d.shape != Drops::Shape::Held && d.shape != Drops::Shape::Grave &&
            now - d.spawn_s > double(tune.despawn_days) * 86400.0 - 600.0) going_.push_back(it->second);
        it = lying_.erase(it);
    }
    for (size_t i = 0; i < going_.size();) {
        Drops::Drop& d = going_[i].d;
        d.fade -= dt / (std::max)(0.05f, tune.fade_s);
        d.going = true;
        d.cut = false;
        if (d.fade <= 0.0f) { going_.erase(going_.begin() + std::ptrdiff_t(i)); continue; }
        all.push_back(d);
        ++i;
    }
    drops.show(all);
}

}  // namespace server
}  // namespace engine
