#include "engine/server/things.h"

#include "engine/build/raft.h"
#include "engine/build/structures.h"
#include "engine/player/items.h"
#include "engine/rocks/mining.h"
#include "engine/server/simulation.h"
#include "engine/server/store.h"
#include "engine/trees/felling.h"
#include "engine/world/game_world.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>

namespace engine {
namespace server {

namespace {

const int kHalf = 1 << 20;               // a brick's place is 21 bits each way

template <class A, class B> void copy(const A* from, B* to, int n) { for (int k = 0; k < n; ++k) to[k] = from[k]; }

uint32_t mix(const void* p, size_t n, uint64_t h = 0xCBF29CE484222325ull) {
    const uint8_t* b = static_cast<const uint8_t*>(p);
    for (; n >= 8; n -= 8, b += 8) {
        uint64_t v;
        std::memcpy(&v, b, 8);
        h = (h ^ v) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 29;
    }
    for (; n; --n, ++b) h = (h ^ *b) * 0x100000001B3ull;
    h ^= h >> 32;
    return uint32_t(h) ? uint32_t(h) : 1u;
}

bool built(const Stores& s) { return s.builds && s.builds->table(); }

bool read_piece(const Stores& s, uint64_t key, PieceState& p) {
    const build::Placed* q = built(s) ? s.builds->find(uint32_t(key)) : nullptr;
    if (!q) return false;
    p.type = int(q->type);
    copy(q->pos, p.pos, 3);
    p.turn[0] = q->rot[1];
    p.turn[1] = q->rot[3];
    p.health = q->health;
    p.placed_s = q->placed_s;
    p.grounded = q->grounded;
    p.world = q->world;
    p.out = q->out;
    p.doused = q->doused;
    p.burns_until = q->burns_until;
    p.doused_at = q->doused_at;
    for (int k = 0; k < build::Placed::kCookSlots; ++k) {
        p.rule[k] = q->cook_rule[k];
        p.cooked[k] = q->cook_rule[k] >= 0 ? q->cook_t[k] : 0.0f;
        if (q->cook_rule[k] >= 0) p.cooked_at = s.world->game_time();
    }
    p.used = q->used_by;
    if (s.items) stored(q->store, *s.items, p.store);
    return true;
}

bool read_drop(const Stores& s, const Drops::Drop& d, DropState& o) {
    if (!Drops::lasting(d) || !s.items) return false;
    const bool grave = d.shape == Drops::Shape::Grave;
    o.item = grave ? -1 : s.items->find(d.item);
    if (!grave && o.item < 0) return false;      // of no table: nobody can carry it
    o.count = d.count;
    o.shape = int(d.shape);
    copy(d.pos, o.pos, 3);
    copy(d.rot, o.rot, 4);
    o.spawn_s = d.spawn_s;
    o.wear = d.wear;
    o.flying = d.flying;
    o.lit = d.lit;
    o.stuck = d.stuck;
    o.tossed = d.tossed;
    o.thrower = d.thrower;
    o.pulled = d.pulled;
    if (d.pulled) { o.puller = d.puller; o.by = uint8_t(d.by); }
    if (!grave) return true;
    o.owner = sendable(d.owner);
    for (const player::Carried& c : d.contents) {
        const int item = s.items->find(c.item);
        if (item >= 0 && c.count > 0 && o.contents.size() < kMaxStacks) o.contents.push_back({item, c.count, c.wear});
    }
    return true;
}

bool read_creature(const Stores& s, const mobs::Mob& m, CreatureState& c) {
    c.id = m.id;
    c.kind = m.kind;
    c.stars = m.stars;
    c.health = (std::max)(0.0f, m.health);
    c.anim = m.anim;
    if (s.suffering) {
        const auto it = s.suffering->find(m.id);
        if (it != s.suffering->end() && it->second.serial == m.serial) {
            c.bleeding = it->second.a.on(kBleeding);
            c.burning = it->second.a.on(kBurning);
        }
    }
    c.moving = m.moving;
    copy(m.moving ? m.pos : m.lay_pos, c.pos, 3);
    c.yaw = std::remainder(m.moving ? m.yaw : m.lay_yaw, 6.2831853f);
    return true;
}

bool read_vessel(const Stores& s, uint64_t key, VesselState& v) {
    const build::Raft* r = s.vessels && key <= 0xFFFFFFFFull ? s.vessels->find(uint32_t(key)) : nullptr;
    if (!r) return false;
    v.type = r->type;
    v.health = (std::max)(0.0f, r->health);
    v.helm = r->helm;
    v.sinking = r->sinking;
    v.sink_s = r->sinking ? r->sink_t : 0.0f;
    v.moving = r->moving;
    v.launching = r->launching();
    float at[3];
    build::Rafts::place(*r, at);
    if (!r->moving) copy(r->lay, at, 3);
    v.at[0] = at[0];
    v.at[1] = at[1];
    v.yaw = std::remainder(at[2], 6.2831853f);
    v.ladder = r->moving ? r->ladder : r->lay_ladder;
    return true;
}

}  // namespace

static_assert(kWorn == player::kWearSlots, "what a person wears, as it is sent");

std::string sendable(const std::string& name, size_t most) {
    std::string out;
    for (char c : name) if (uint8_t(c) >= 0x20 && uint8_t(c) != 0x7F && out.size() < most) out += c;
    // Not half a letter.
    size_t i = out.size();
    while (i > 0 && (uint8_t(out[i - 1]) & 0xC0) == 0x80) --i;
    if (i > 0 && uint8_t(out[i - 1]) >= 0xC0) {
        const uint8_t head = uint8_t(out[i - 1]);
        if (out.size() - i + 1 < size_t(head >= 0xF0 ? 4 : head >= 0xE0 ? 3 : 2)) out.resize(i - 1);
    }
    return out;
}

uint64_t brick_number(const BrickKey& k) {
    return (uint64_t(uint32_t(k.x + kHalf)) << 42) | (uint64_t(uint32_t(k.y + kHalf)) << 21) | uint64_t(uint32_t(k.z + kHalf));
}
BrickKey brick_at(uint64_t n) {
    const uint64_t m = (1ull << 21) - 1;
    return BrickKey{int((n >> 42) & m) - kHalf, int((n >> 21) & m) - kHalf, int(n & m) - kHalf};
}

void things(const Stores& s, What w, std::vector<uint64_t>& out) {
    out.clear();
    switch (w) {
    case What::Brick: for (const auto& b : s.world->edits().all()) out.push_back(brick_number(b.first)); break;
    case What::Piece: if (built(s)) for (const build::Placed& q : s.builds->pieces()) out.push_back(q.id); break;
    case What::Tree: s.felling->touched_trees(out); break;
    case What::Log: s.felling->logs(out); break;
    case What::Ore: for (const auto& n : s.mining->all()) out.push_back(n.first); break;
    case What::Plant: s.world->forage().all_done(out); break;
    case What::Drop: for (const Drops::Drop& d : s.world->drops().drops()) if (Drops::lasting(d)) out.push_back(d.id); break;
    case What::Creature: if (s.creatures) for (const mobs::Mob& m : s.creatures->live()) out.push_back(m.serial); break;
    case What::Person: if (s.looks) for (const auto& p : s.looks->all) out.push_back(uint64_t(p.first)); break;
    case What::Vessel: if (s.vessels) for (const build::Raft& r : s.vessels->list()) out.push_back(r.id); break;
    case What::kCount: break;
    }
}

bool read(const Stores& s, What w, uint64_t key, Event& e) {
    e = Event();
    e.tell = Tell::Thing;
    e.what = w;
    e.key = key;
    switch (w) {
    case What::Piece: return read_piece(s, key, e.piece);
    case What::Tree: {
        TreeFelling::TreeState t;
        if (!s.felling->tree_state(uint32_t(key), t)) return false;
        e.tree.damage = t.damage;
        e.tree.felled = t.felled;
        e.tree.stump = t.stump;
        if (!t.stump) return true;
        e.tree.model = int(t.model);
        e.tree.scale = t.scale;
        copy(t.base, e.tree.base, 3);
        copy(t.rot, e.tree.rot, 4);
        return true;
    }
    case What::Log: {
        TreeFelling::LogState l;
        if (!s.felling->log_state(key, l)) return false;
        e.log.tree = l.tree;
        e.log.model = int(l.model);
        e.log.scale = l.scale;
        e.log.stage = l.stage;
        e.log.crowned = l.crowned;
        e.log.moving = l.moving;
        e.log.held = l.held;
        e.log.lo = l.lo;
        e.log.hi = l.hi;
        e.log.health = l.health;
        copy(l.pos, e.log.pos, 3);
        copy(l.rot, e.log.rot, 4);
        return true;
    }
    case What::Ore: {
        const auto it = s.mining->all().find(key);
        if (it == s.mining->all().end()) return false;
        e.ore.taken = it->second.taken;
        e.ore.left = it->second.left;
        return true;
    }
    case What::Plant: {
        Forage::Done d;
        if (!s.world->forage().done(uint32_t(key), d)) return false;
        e.plant.picked = d.picked;
        e.plant.when = d.when;
        e.plant.blows = d.blows;
        return true;
    }
    case What::Drop: {
        const Drops::Drop* d = s.world->drops().find(uint32_t(key));
        return d && read(s, *d, e);
    }
    case What::Creature: {
        const mobs::Mob* m = s.creatures ? s.creatures->by_serial(key) : nullptr;
        return m && read(s, *m, e);
    }
    case What::Person: {
        if (!s.looks || key > uint64_t(kMaxPlayer)) return false;
        const auto it = s.looks->all.find(int(key));
        if (it == s.looks->all.end()) return false;
        e.person = it->second.is;
        return true;
    }
    case What::Vessel: return read_vessel(s, key, e.vessel);
    case What::Brick: case What::kCount: break;
    }
    return false;
}

bool read(const Stores& s, const Drops::Drop& d, Event& e) {
    e = Event();
    e.tell = Tell::Thing;
    e.what = What::Drop;
    e.key = d.id;
    return read_drop(s, d, e.lying);
}

bool read(const Stores& s, const mobs::Mob& m, Event& e) {
    e = Event();
    e.tell = Tell::Thing;
    e.what = What::Creature;
    e.key = m.serial;
    return read_creature(s, m, e.creature);
}

void brick_parts(uint64_t key, const Brick& b, std::vector<Event>& out) {
    out.clear();
    bool alike = true;
    int first = -1;
    for (int i = 0; i < kBrickVoxels && alike; ++i) {
        if (!(b.edited[i >> 5] & (1u << (i & 31)))) continue;
        if (first < 0) first = i;
        alike = b.material[i] == b.material[first];
    }
    Event e;
    e.tell = Tell::Thing;
    e.what = What::Brick;
    e.key = key;
    e.brick.first = true;
    const size_t each = alike ? 4 : 5;   // bytes a voxel
    size_t full = 0;
    for (int w = 0; w < kBrickMaskWords; ++w) {
        size_t n = 0;
        for (uint32_t m = b.edited[w]; m; m &= m - 1) ++n;
        const size_t more = (n ? 4 : 0) + n * each;
        if (full + more > kMaxMessage - 64) {                // what a part has besides is under that
            out.push_back(e);
            e.brick = BrickPart();
            full = 0;
        }
        full += more;
        if (e.brick.mask.empty()) e.brick.word = w;
        e.brick.mask.push_back(b.edited[w]);
        for (int i = w * 32; i < w * 32 + 32; ++i) {
            if (!(b.edited[w] & (1u << (i & 31)))) continue;
            e.brick.density.push_back(b.density[i]);
            if (!alike || e.brick.material.empty()) e.brick.material.push_back(b.material[i]);
        }
    }
    e.brick.last = true;
    out.push_back(e);
}

bool put(const Stores& s, const Event& e) {
    switch (e.what) {
    case What::Piece: {
        const PieceState& p = e.piece;
        if (!built(s) || !s.builds->table()->valid(p.type) || e.key == 0) return false;
        build::Placed q;
        q.id = uint32_t(e.key);
        q.type = uint16_t(p.type);
        copy(p.pos, q.pos, 3);
        q.rot[0] = q.rot[2] = 0.0f;
        q.rot[1] = p.turn[0];
        q.rot[3] = p.turn[1];
        q.health = p.health;
        q.placed_s = p.placed_s;
        q.grounded = p.grounded;
        q.world = p.world;
        q.out = p.out;
        q.doused = p.doused;
        q.burns_until = p.burns_until;
        q.doused_at = p.doused_at;
        const size_t rules = (*s.builds->table())[p.type].cook.size();
        for (int k = 0; k < build::Placed::kCookSlots; ++k) {
            if (p.rule[k] >= int(rules)) return false;
            q.cook_rule[k] = int8_t(p.rule[k]);
            q.cook_t[k] = p.cooked[k];
        }
        q.used_by = p.used;
        if (!p.store.empty()) {
            if (!s.items || int(p.store.size()) > (*s.builds->table())[p.type].store_slots) return false;
            for (const Stack& k : p.store) {
                if (k.item >= 0 && !s.items->valid(k.item)) return false;
                q.store.push_back(k.item < 0 ? player::Carried() : player::Carried{(*s.items)[k.item].id, k.count, k.wear});
            }
        }
        // It has cooked on while this was on its way.
        const double since = s.world->game_time() - p.cooked_at;
        if (p.cooked_at > 0.0 && since > 0.0 && s.items && s.builds->cook_fire(q))
            for (int k = 0; k < build::Placed::kCookSlots; ++k)
                if (q.cook_rule[k] >= 0) q.cook_t[k] += float(since * double(s.items->day_length_s) / 86400.0);
        s.builds->put(q);
        return true;
    }
    case What::Tree: {
        TreeFelling::TreeState t;
        t.id = uint32_t(e.key);
        t.damage = e.tree.damage;
        t.felled = e.tree.felled;
        t.stump = e.tree.stump;
        t.model = uint32_t(e.tree.model);
        t.scale = e.tree.scale;
        copy(e.tree.base, t.base, 3);
        copy(e.tree.rot, t.rot, 4);
        s.felling->put_tree(t);
        return true;
    }
    case What::Log: {
        TreeFelling::LogState l;
        l.key = e.key;
        l.tree = e.log.tree;
        l.model = uint32_t(e.log.model);
        l.scale = e.log.scale;
        l.stage = e.log.stage;
        l.crowned = e.log.crowned;
        l.moving = e.log.moving;
        l.held = e.log.held;
        l.lo = e.log.lo;
        l.hi = e.log.hi;
        l.health = e.log.health;
        copy(e.log.pos, l.pos, 3);
        copy(e.log.rot, l.rot, 4);
        s.felling->put_log(l);
        return true;
    }
    case What::Ore: {
        Mining::Node n;
        n.taken = e.ore.taken;
        n.left = e.ore.left;
        s.mining->put(e.key, &n);
        s.world->rock_field().set_mined(e.key, n.left);
        s.world->rock_field().commit_drops();
        return true;
    }
    case What::Plant: {
        Forage::Done d;
        d.picked = e.plant.picked;
        d.when = e.plant.when;
        d.blows = e.plant.blows;
        s.world->forage().put(uint32_t(e.key), d);
        return true;
    }
    case What::Drop: {
        const DropState& o = e.lying;
        const bool grave = o.shape == int(Drops::Shape::Grave);
        if (e.key == 0 || !s.items || grave != (o.item < 0) || (!grave && !s.items->valid(o.item))) return false;
        Drops::Drop d;
        d.id = uint32_t(e.key);
        d.count = o.count;
        d.shape = Drops::Shape(o.shape);
        if (!grave) d.item = (*s.items)[o.item].id;
        copy(o.pos, d.pos, 3);
        copy(o.rot, d.rot, 4);
        d.spawn_s = o.spawn_s;
        d.wear = o.wear;
        d.flying = o.flying;
        d.lit = o.lit;
        d.stuck = o.stuck;
        d.tossed = o.tossed;
        d.thrower = o.thrower;
        d.pulled = o.pulled;
        d.puller = o.puller;
        d.by = Drops::PullBy(o.by);
        d.owner = o.owner;
        for (const Stack& k : o.contents) {
            if (!s.items->valid(k.item)) return false;
            d.contents.push_back({(*s.items)[k.item].id, k.count, k.wear});
        }
        s.world->drops().put(d);
        return true;
    }
    case What::Creature: {
        const CreatureState& c = e.creature;
        const mobs::CreatureTable* t = s.creatures ? s.creatures->table() : nullptr;
        if (e.key == 0 || !t || c.kind < 0 || size_t(c.kind) >= t->kinds.size()) return false;
        mobs::Mob m;
        m.serial = e.key;
        m.id = c.id;
        m.kind = c.kind;
        m.stars = c.stars;
        m.health = c.health;
        m.anim = c.anim;
        m.moving = c.moving;
        copy(c.pos, m.pos, 3);
        copy(c.pos, m.lay_pos, 3);
        m.yaw = m.lay_yaw = c.yaw;
        s.creatures->put_live(m);
        if (!s.suffering) return true;
        // Whether, and not how long yet: that is the host's to say, by saying it is over.
        mobs::Suffering q;
        q.serial = m.serial;
        q.a.left[kBleeding] = c.bleeding ? 1.0f : 0.0f;
        q.a.left[kBurning] = c.burning ? 1.0f : 0.0f;
        if (c.bleeding || c.burning) (*s.suffering)[m.id] = q;
        else s.suffering->erase(m.id);
        return true;
    }
    case What::Person: {
        if (!s.looks || !s.items || e.key == 0 || e.key > uint64_t(kMaxPlayer) || !wearable(e.person, *s.items)) return false;
        s.looks->set(int(e.key), e.person, e.when);
        return true;
    }
    case What::Vessel: {
        if (!s.vessels) return false;
        const VesselState& v = e.vessel;
        build::Raft r;
        r.id = uint32_t(e.key);
        r.type = v.type;
        r.health = v.health;
        r.helm = v.helm;
        r.sinking = v.sinking;
        r.sink_t = v.sink_s;
        r.moving = v.moving;
        r.dropping = v.launching;
        r.pos[1] = s.world->ground().params().sea_level;
        r.lay[0] = v.at[0];
        r.lay[1] = v.at[1];
        r.lay[2] = v.yaw;
        r.lay_ladder = v.ladder;
        return s.vessels->put(r);
    }
    case What::Brick: case What::kCount: break;
    }
    return false;
}

void take(const Stores& s, What w, uint64_t key) {
    switch (w) {
    case What::Brick: if (s.world->edits().find(brick_at(key))) s.world->put_brick(brick_at(key), nullptr); break;
    case What::Piece: if (built(s)) s.builds->remove(uint32_t(key)); break;
    case What::Tree: { TreeFelling::TreeState t; t.id = uint32_t(key); s.felling->put_tree(t); break; }   // as nobody touched it
    case What::Log: s.felling->take_log(key); break;
    case What::Ore:
        s.mining->put(key, nullptr);
        s.world->rock_field().clear_mined(key);
        s.world->rock_field().commit_drops();
        break;
    case What::Plant: s.world->forage().put(uint32_t(key), Forage::Done()); break;
    case What::Drop: s.world->drops().remove(uint32_t(key)); break;
    case What::Creature: {
        const mobs::Mob* m = s.creatures ? s.creatures->by_serial(key) : nullptr;
        if (!m) break;
        if (s.suffering) s.suffering->erase(m->id);
        s.creatures->take_live(key);
        break;
    }
    case What::Person: if (s.looks) s.looks->all.erase(int(key)); break;
    case What::Vessel: if (s.vessels) s.vessels->remove(uint32_t(key)); break;
    case What::kCount: break;
    }
}

uint32_t mark(const Stores& s, What w, uint64_t key) {
    if (w == What::Brick) {
        const Brick* b = s.world->edits().find(brick_at(key));
        if (!b) return 0;
        // Only what the brick holds: the rest was never written.
        uint64_t h = mix(b->edited, sizeof b->edited);
        for (int g = 0; g < kBrickMaskWords; ++g) {
            if (!b->edited[g]) continue;
            float d[32];
            uint8_t m[32];
            int n = 0;
            for (int i = g * 32; i < g * 32 + 32; ++i)
                if (b->edited[g] & (1u << (i & 31))) { d[n] = b->density[i]; m[n++] = b->material[i]; }
            h = mix(d, size_t(n) * 4, h);
            h = mix(m, size_t(n), h);
        }
        return uint32_t(h) ? uint32_t(h) : 1u;
    }
    Event e;
    return read(s, w, key, e) ? mark(std::move(e)) : 0;
}

uint32_t mark(Event e) {
    e.piece.out = false;                                  // each works it out from the clock
    for (float& c : e.piece.cooked) c = 0.0f;
    e.piece.cooked_at = 0.0;
    if (e.log.moving) { std::memset(e.log.pos, 0, sizeof e.log.pos); std::memset(e.log.rot, 0, sizeof e.log.rot); e.log.rot[3] = 1.0f; }
    if (e.lying.flying || e.lying.pulled) {
        std::memset(e.lying.pos, 0, sizeof e.lying.pos);
        std::memset(e.lying.rot, 0, sizeof e.lying.rot);
        e.lying.rot[3] = 1.0f;
    }
    if (e.creature.moving) { std::memset(e.creature.pos, 0, sizeof e.creature.pos); e.creature.yaw = 0.0f; }
    if (e.vessel.moving) { e.vessel.at[0] = e.vessel.at[1] = e.vessel.yaw = 0.0f; e.vessel.ladder = 0; }
    e.vessel.sink_s = 0.0f;
    e.when = 0.0;
    e.cuts = 0;
    static thread_local std::vector<uint8_t> b;
    b.clear();
    return event_bytes(e, &b) ? mix(b.data(), b.size()) : 0;
}

bool place_of(const Stores& s, What w, uint64_t key, float at[2]) {
    const worldgen::ArchetypeTable& t = s.world->ground().table();
    auto cell = [&](int i, int j, float size) { at[0] = (float(i) + 0.5f) * size; at[1] = (float(j) + 0.5f) * size; return true; };
    switch (w) {
    case What::Brick: { const BrickKey k = brick_at(key); return cell(k.x, k.z, float(kBrickSide) * kEditVoxel); }
    case What::Tree: { int i = 0, j = 0; worldgen::tree_cell(uint32_t(key), i, j); return cell(i, j, t.trees.cell); }
    case What::Ore: {
        const size_t kind = size_t(key >> 48);
        return kind < t.rocks.kinds.size() && cell(int((key >> 24) & 0xFFFFFF) - 8388608, int(key & 0xFFFFFF) - 8388608, t.rocks.kinds[kind].cell);
    }
    case What::Plant: {
        const size_t kind = size_t((key >> 28) & 15);
        return kind < t.forage.species.size() && cell(int((key >> 13) & 0x1FFF) - 4096, int(key & 0x1FFF) - 4096, t.forage.species[kind].cell);
    }
    case What::Piece: {
        const build::Placed* q = built(s) ? s.builds->find(uint32_t(key)) : nullptr;
        if (q) { at[0] = q->pos[0]; at[1] = q->pos[2]; }
        return q != nullptr;
    }
    case What::Log: {
        TreeFelling::LogState l;
        if (!s.felling->log_state(key, l)) return false;
        at[0] = l.pos[0];
        at[1] = l.pos[2];
        return true;
    }
    case What::Drop: {
        const Drops::Drop* d = s.world->drops().find(uint32_t(key));
        if (d) { at[0] = d->pos[0]; at[1] = d->pos[2]; }
        return d != nullptr;
    }
    case What::Creature: {
        const mobs::Mob* m = s.creatures ? s.creatures->by_serial(key) : nullptr;
        if (m) { at[0] = m->pos[0]; at[1] = m->pos[2]; }
        return m != nullptr;
    }
    case What::Vessel: {
        const build::Raft* r = s.vessels ? s.vessels->find(uint32_t(key)) : nullptr;
        if (r) { at[0] = r->pos[0]; at[1] = r->pos[2]; }
        return r != nullptr;
    }
    // Wherever they are: there are not many of them.
    case What::Person: case What::kCount: break;
    }
    return false;
}

bool wearable(const PersonState& p, const player::ItemTable& items) {
    for (int k = 0; k < kWorn; ++k)
        if (p.wears[k] >= 0 && (!items.valid(p.wears[k]) || items[p.wears[k]].kind != player::ItemKind::Wear || items[p.wears[k]].wear.slot != k)) return false;
    return p.hand < 0 || (items.valid(p.hand) && items[p.hand].kind == player::ItemKind::Tool);
}

// --- what moves --------------------------------------------------------------------

Place::Of place_of_kind(What w) {
    return w == What::Log ? Place::Of::Log : w == What::Drop ? Place::Of::Drop : w == What::Person ? Place::Of::Person : w == What::Vessel ? Place::Of::Vessel
                                                                                                                                             : Place::Of::Creature;
}

bool place_now(const Stores& s, What w, uint64_t key, Place& p, bool& moving) {
    Event e;
    if (!moves(w) || !read(s, w, key, e) || !place_told(e, p, moving)) return false;
    if (w != What::Creature || !s.sim) return true;
    const uint32_t id = e.creature.id;
    if (const mobs::Locomotion::Body* b = s.sim->loco.body(id)) {
        if (b->serial == key) { p.speed = b->speed; p.grounded = b->grounded; p.swimming = b->swimming; }
    }
    p.blow = s.sim->combat.blow(id, p.lands, p.at);
    const Poise* q = s.sim->combat.poise(id);
    if (q && q->staggered()) { p.stagger = q->left; p.fore = q->fore; }
    return true;
}

bool place_told(const Event& e, Place& p, bool& moving) {
    p = Place();
    p.of = place_of_kind(e.what);
    p.key = e.key;
    p.cuts = e.cuts;
    switch (e.what) {
    case What::Creature:
        copy(e.creature.pos, p.pos, 3);
        p.yaw = e.creature.yaw;
        p.anim = e.creature.anim;
        moving = e.creature.moving;
        break;
    case What::Log:
        copy(e.log.pos, p.pos, 3);
        copy(e.log.rot, p.rot, 4);
        moving = e.log.moving;
        break;
    case What::Drop:
        copy(e.lying.pos, p.pos, 3);
        copy(e.lying.rot, p.rot, 4);
        moving = e.lying.flying || e.lying.pulled;
        break;
    case What::Vessel:
        p.pos[0] = e.vessel.at[0];
        p.pos[2] = e.vessel.at[1];
        p.yaw = e.vessel.yaw;
        p.with = e.vessel.ladder;
        moving = e.vessel.moving;
        break;
    default: return false;
    }
    p.still = !moving;
    return true;
}

// --- two worlds ------------------------------------------------------------------

namespace {

// One that is asked about on both sides, and the names of the fields that differ.
std::string in_words(const std::string& v) { return v; }
std::string in_words(double v) { char s[32]; std::snprintf(s, sizeof s, "%.17g", v); return s; }
std::string in_words(float v) { char s[32]; std::snprintf(s, sizeof s, "%.9g", double(v)); return s; }
template <class T> std::string in_words(const T& v) { return std::to_string(static_cast<long long>(v)); }
struct Look {
    std::string bad;
    std::string* say = nullptr;          // facts: what the first has, by the way
    template <class T> void is(const char* name, const T& a, const T& b) {
        if (say) *say += std::string("; ") + name + "=" + in_words(a);
        if (!(a == b)) bad += std::string(bad.empty() ? "" : ", ") + name;
    }
    // Within `by`, and in the facts too.
    void about(const char* name, float a, float b, float by) {
        if (say) *say += std::string("; ") + name + "~" + in_words(by) + "=" + in_words(a);
        if (!(std::fabs(a - b) < by)) bad += std::string(bad.empty() ? "" : ", ") + name;
    }
    template <class T> void are(const char* name, const T* a, const T* b, int n) {
        if (say) for (int k = 0; k < n; ++k) *say += (k ? " " : std::string("; ") + name + "=") + in_words(a[k]);
        for (int k = 0; k < n; ++k) if (!(a[k] == b[k])) { bad += std::string(bad.empty() ? "" : ", ") + name; return; }
    }
};

size_t compare(const Stores& a, const Stores& b, const float near_to[2], float reach, size_t most, std::vector<std::string>& out,
               std::vector<std::string>* say) {
    out.clear();
    size_t n = 0;
    auto differs = [&](What w, uint64_t key, const std::string& how) {
        ++n;
        char s[320];
        std::snprintf(s, sizeof s, "%s %llu: %s", what_name(w), static_cast<unsigned long long>(key), how.c_str());
        if (out.size() < most) out.push_back(s);
    };
    auto asked = [&](const Drops::Drop& d) {
        return Drops::lasting(d) && !d.flying && !d.pulled && std::hypot(d.pos[0] - near_to[0], d.pos[2] - near_to[1]) <= reach;
    };
    // The one's things against the other's: `both` looks at one that is in each.
    auto each = [&](What w, const std::function<void(uint64_t, Look&)>& both) {
        std::vector<uint64_t> of_a, of_b;
        things(a, w, of_a);
        things(b, w, of_b);
        if (w == What::Creature) {
            // By the first's word: in the second one on its way is where it set out.
            auto away = [&](uint64_t k) {
                const mobs::Mob* m = a.creatures ? a.creatures->by_serial(k) : nullptr;
                if (!m && b.creatures) m = b.creatures->by_serial(k);
                return !m || std::hypot(m->pos[0] - near_to[0], m->pos[2] - near_to[1]) > reach;
            };
            of_a.erase(std::remove_if(of_a.begin(), of_a.end(), away), of_a.end());
            of_b.erase(std::remove_if(of_b.begin(), of_b.end(), away), of_b.end());
        }
        if (w == What::Drop) {
            auto other = [&](const Stores& s) {
                return [&asked, &s](uint64_t k) { const Drops::Drop* d = s.world->drops().find(uint32_t(k)); return !d || !asked(*d); };
            };
            of_a.erase(std::remove_if(of_a.begin(), of_a.end(), other(a)), of_a.end());
            of_b.erase(std::remove_if(of_b.begin(), of_b.end(), other(b)), of_b.end());
        }
        std::sort(of_a.begin(), of_a.end());
        std::sort(of_b.begin(), of_b.end());
        size_t i = 0, j = 0;
        while (i < of_a.size() || j < of_b.size()) {
            if (j == of_b.size() || (i < of_a.size() && of_a[i] < of_b[j])) { differs(w, of_a[i++], "only in the first"); continue; }
            if (i == of_a.size() || of_b[j] < of_a[i]) { differs(w, of_b[j++], "only in the second"); continue; }
            Look l;
            std::string said = std::string(what_name(w)) + " " + std::to_string(static_cast<unsigned long long>(of_a[i]));
            if (say) l.say = &said;
            both(of_a[i], l);
            if (say) say->push_back(said);
            if (!l.bad.empty()) differs(w, of_a[i], l.bad);
            ++i;
            ++j;
        }
    };
    each(What::Brick, [&](uint64_t key, Look& l) {
        const Brick &p = *a.world->edits().find(brick_at(key)), &q = *b.world->edits().find(brick_at(key));
        l.are("which voxels", p.edited, q.edited, kBrickMaskWords);
        if (!l.bad.empty()) return;
        int d = 0, m = 0;
        uint32_t all = 2166136261u;
        for (int i = 0; i < kBrickVoxels; ++i) {
            if (!(p.edited[i >> 5] & (1u << (i & 31)))) continue;
            uint32_t bits = 0;
            const float v = float(p.density[i]);
            std::memcpy(&bits, &v, sizeof bits);
            all = ((all ^ bits) * 16777619u ^ uint32_t(p.material[i])) * 16777619u;
            d += p.density[i] == q.density[i] ? 0 : 1;
            m += p.material[i] == q.material[i] ? 0 : 1;
        }
        l.is("all of it", all, all);
        l.is("density", d, 0);
        l.is("material", m, 0);
    });
    if (built(a) != built(b)) differs(What::Piece, 0, "only one of them can have any");
    if (built(a) && built(b)) each(What::Piece, [&](uint64_t key, Look& l) {
        const build::Placed &p = *a.builds->find(uint32_t(key)), &q = *b.builds->find(uint32_t(key));
        l.is("type", p.type, q.type);
        l.are("place", p.pos, q.pos, 3);
        l.are("turn", p.rot, q.rot, 4);
        l.is("health", p.health, q.health);
        l.is("when", p.placed_s, q.placed_s);
        l.is("grounded", p.grounded, q.grounded);
        l.is("the world's", p.world, q.world);
        l.is("fuel", p.burns_until, q.burns_until);
        l.is("out", p.out, q.out);
        l.is("doused", p.doused, q.doused);
        l.is("doused when", p.doused_at, q.doused_at);
        for (int k = 0; k < build::Placed::kCookSlots; ++k) {
            l.is("meat", p.cook_rule[k], q.cook_rule[k]);
            if (p.cook_rule[k] >= 0 && q.cook_rule[k] >= 0) l.about("how done", p.cook_t[k], q.cook_t[k], 1.0f);
        }
        bool same = p.store.size() == q.store.size();
        for (size_t i = 0; same && i < p.store.size(); ++i)
            same = p.store[i].item == q.store[i].item && p.store[i].count == q.store[i].count && p.store[i].wear == q.store[i].wear;
        l.is("stored", same, true);
        l.is("open", p.used_by, q.used_by);
    });
    each(What::Tree, [&](uint64_t key, Look& l) {
        TreeFelling::TreeState p, q;
        a.felling->tree_state(uint32_t(key), p);
        b.felling->tree_state(uint32_t(key), q);
        l.is("damage", p.damage, q.damage);
        l.is("felled", p.felled, q.felled);
        l.is("stump", p.stump, q.stump);
        l.is("model", p.model, q.model);
        l.is("scale", p.scale, q.scale);
        l.are("place", p.base, q.base, 3);
        l.are("turn", p.rot, q.rot, 4);
    });
    each(What::Log, [&](uint64_t key, Look& l) {
        TreeFelling::LogState p, q;
        a.felling->log_state(key, p);
        b.felling->log_state(key, q);
        l.is("tree", p.tree, q.tree);
        l.is("model", p.model, q.model);
        l.is("scale", p.scale, q.scale);
        l.is("stage", p.stage, q.stage);
        l.is("crown", p.crowned, q.crowned);
        l.is("moving", p.moving, q.moving);
        l.is("held", p.held, q.held);
        l.is("from", p.lo, q.lo);
        l.is("to", p.hi, q.hi);
        l.is("health", p.health, q.health);
        if (p.moving) return;
        l.are("place", p.pos, q.pos, 3);
        l.are("turn", p.rot, q.rot, 4);
    });
    each(What::Ore, [&](uint64_t key, Look& l) {
        const Mining::Node p = a.mining->all().at(key), q = b.mining->all().at(key);
        l.is("taken", p.taken, q.taken);
        l.is("left", p.left, q.left);
    });
    each(What::Plant, [&](uint64_t key, Look& l) {
        Forage::Done p, q;
        a.world->forage().done(uint32_t(key), p);
        b.world->forage().done(uint32_t(key), q);
        l.is("picked", p.picked, q.picked);
        l.is("when", p.when, q.when);
        l.is("blows", p.blows, q.blows);
    });
    each(What::Drop, [&](uint64_t key, Look& l) {
        const Drops::Drop &p = *a.world->drops().find(uint32_t(key)), &q = *b.world->drops().find(uint32_t(key));
        l.is("item", p.item, q.item);
        l.is("count", p.count, q.count);
        l.is("shape", p.shape, q.shape);
        l.are("place", p.pos, q.pos, 3);
        l.are("turn", p.rot, q.rot, 4);
        l.is("when", p.spawn_s, q.spawn_s);
        l.is("wear", p.wear, q.wear);
        l.is("lit", p.lit, q.lit);
        l.is("stuck", p.stuck, q.stuck);
        l.is("tossed", p.tossed, q.tossed);
        l.is("thrower", p.thrower, q.thrower);
        l.is("owner", p.owner, q.owner);
        bool same = p.contents.size() == q.contents.size();
        for (size_t i = 0; same && i < p.contents.size(); ++i)
            same = p.contents[i].item == q.contents[i].item && p.contents[i].count == q.contents[i].count && p.contents[i].wear == q.contents[i].wear;
        l.is("contents", same, true);
    });
    each(What::Creature, [&](uint64_t key, Look& l) {
        const mobs::Mob &p = *a.creatures->by_serial(key), &q = *b.creatures->by_serial(key);
        l.is("id", p.id, q.id);
        l.is("kind", p.kind, q.kind);
        l.is("stars", p.stars, q.stars);
        l.is("health", p.health, q.health);
        l.is("doing", p.anim, q.anim);
        l.is("moving", p.moving, q.moving);
        auto has = [&](const Stores& s, const mobs::Mob& m, int c) {
            if (!s.suffering) return false;
            const auto it = s.suffering->find(m.id);
            return it != s.suffering->end() && it->second.serial == m.serial && it->second.a.on(c);
        };
        l.is("bleeding", has(a, p, kBleeding), has(b, q, kBleeding));
        l.is("burning", has(a, p, kBurning), has(b, q, kBurning));
        if (p.moving) return;
        l.are("place", p.lay_pos, q.lay_pos, 3);
        l.about("facing", p.lay_yaw - q.lay_yaw > 3.0f || p.lay_yaw - q.lay_yaw < -3.0f ? q.lay_yaw + std::remainder(p.lay_yaw - q.lay_yaw, 6.2831853f) : p.lay_yaw, q.lay_yaw, 1.0e-4f);
    });
    each(What::Person, [&](uint64_t key, Look& l) {
        const PersonState &p = a.looks->all.at(int(key)).is, &q = b.looks->all.at(int(key)).is;
        l.is("name", p.name, q.name);
        l.is("there", p.there, q.there);
        l.are("wears", p.wears, q.wears, kWorn);
        l.is("in hand", p.hand, q.hand);
        l.is("lit", p.lit, q.lit);
        l.is("shield on the arm", p.on_arm, q.on_arm);
        l.is("bleeding", p.bleeding, q.bleeding);
        l.is("burning", p.burning, q.burning);
        l.is("off the map", p.hidden, q.hidden);
    });
    // Not that one is being launched: it is over in a second, and each has its own second.
    each(What::Vessel, [&](uint64_t key, Look& l) {
        const build::Raft &p = *a.vessels->find(uint32_t(key)), &q = *b.vessels->find(uint32_t(key));
        l.is("type", p.type, q.type);
        l.is("health", p.health, q.health);
        l.is("at the helm", p.helm, q.helm);
        l.is("sinking", p.sinking, q.sinking);
        l.is("moving", p.moving, q.moving);
        if (p.moving) return;
        l.are("place", p.lay, q.lay, 2);
        l.about("heading", std::remainder(p.lay[2], 6.2831853f), std::remainder(p.lay[2], 6.2831853f) + std::remainder(q.lay[2] - p.lay[2], 6.2831853f), 1.0e-4f);
        l.is("sail", p.lay_ladder, q.lay_ladder);
    });
    return n;
}

}  // namespace

size_t differences(const Stores& a, const Stores& b, const float near_to[2], float reach, size_t most, std::vector<std::string>& out) {
    return compare(a, b, near_to, reach, most, out, nullptr);
}
void facts(const Stores& s, const float near_to[2], float reach, std::vector<std::string>& out) {
    std::vector<std::string> none;
    out.clear();
    compare(s, s, near_to, reach, 0, none, &out);
}
size_t differences(const std::vector<std::string>& a, const std::vector<std::string>& b, size_t most, std::vector<std::string>& out) {
    out.clear();
    size_t n = 0;
    auto differs = [&](const std::string& s) { ++n; if (out.size() < most) out.push_back(s); };
    auto fields = [](const std::string& s) {
        std::vector<std::string> v;
        for (size_t i = 0; i <= s.size();) {
            const size_t e = (std::min)(s.find("; ", i), s.size());
            v.push_back(s.substr(i, e - i));
            i = e + 2;
        }
        return v;
    };
    std::map<std::string, std::vector<std::string> > in_a, in_b;
    for (const std::string& s : a) { std::vector<std::string> f = fields(s); in_a[f[0]] = f; }
    for (const std::string& s : b) { std::vector<std::string> f = fields(s); in_b[f[0]] = f; }
    for (const auto& q : in_b) if (!in_a.count(q.first)) differs(q.first + ": only in the second");
    for (const auto& p : in_a) {
        const auto q = in_b.find(p.first);
        if (q == in_b.end()) { differs(p.first + ": only in the first"); continue; }
        std::string bad;
        for (size_t i = 1; i < (std::max)(p.second.size(), q->second.size()); ++i) {
            const std::string x = i < p.second.size() ? p.second[i] : "nothing", y = i < q->second.size() ? q->second[i] : "nothing";
            if (x == y) continue;
            // name~within=value
            const size_t t = x.find('~'), e = x.find('=');
            if (t != std::string::npos && e != std::string::npos && t < e && y.compare(0, e + 1, x, 0, e + 1) == 0) {
                const double by = std::atof(x.c_str() + t + 1), off = std::fabs(std::remainder(std::atof(x.c_str() + e + 1) - std::atof(y.c_str() + e + 1), 6.2831853));
                if (off < by || std::fabs(std::atof(x.c_str() + e + 1) - std::atof(y.c_str() + e + 1)) < by) continue;
            }
            bad += (bad.empty() ? "" : ", ") + x + " against " + y;
        }
        if (!bad.empty()) differs(p.first + ": " + bad);
    }
    return n;
}

}  // namespace server
}  // namespace engine
