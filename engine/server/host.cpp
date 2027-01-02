#include "engine/server/host.h"
#include "engine/server/logs.h"

#include "engine/build/placement.h"
#include "engine/build/raft.h"
#include "engine/build/structures.h"
#include "engine/rocks/mining.h"
#include "engine/server/simulation.h"
#include "engine/server/store.h"
#include "engine/server/story.h"
#include "engine/server/things.h"
#include "engine/world/game_world.h"

#include <algorithm>
#include <cmath>

namespace engine {
namespace server {

namespace {

// How near what is struck must be to where they say they struck it: it has moved
// since, and so has their picture of it.
const float kMoved = 2.5f;
const float kThrownFar = 250.0f;          // the longest flight there is
const float kUseReach = 3.0f;             // E, from the hand (main.cpp's kPickReach and what a big thing adds)
const float kBuildReach = 5.0f;           // the hammer's
const float kPieceSpan = 4.0f;            // ... to the middle of a big piece whose near side is in it
const float kWakesWithin = 6.0f;          // of the bed, or of the start
const float kDigFar = 80.0f;              // the jackhammer's, a testing tool
const float kGather = 7.0f;               // pick-up reach at its longest, and a drop's own size

float off(const float a[3], const float b[3]) {
    return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
}
// Of a purse: what it takes to look into it, whether or not it is then done.
float price(Ask a) {
    switch (a) {
    case Ask::Dig: case Ask::Place: case Ask::SetDown: case Ask::Toss: case Ask::Throw: case Ask::Look: case Ask::Talk: return 3.0f;
    case Ask::Ping: return 5.0f;
    case Ask::Grave: case Ask::Site: return 10.0f;
    default: return 1.0f;
    }
}
// A number for a whole one, 0..1: the same every time.
float chance_of(uint64_t n) {
    uint64_t x = n + 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    x ^= x >> 31;
    return float(x >> 40) / 16777216.0f;
}

}  // namespace

void Host::tick(float dt) {
    for (auto& s : seats_) {
        s.second.purse = (std::min)(kPurse, s.second.purse + kEarns * dt);
        s.second.buried = (std::max)(0.0f, s.second.buried - dt);
    }
}

void Host::receive(const Request& q, std::vector<Answer>& out, bool far_off) {
    Seat& s = seats_[q.player];
    auto afford = [&](float cost) {
        if (!far_off) return true;
        if (s.purse < cost) { ++tally.unpaid; return false; }
        s.purse -= cost;
        return true;
    };
    if (q.id != s.next && !afford(0.25f)) return;
    if (q.id < s.next) {                       // done already
        ++tally.again;
        const auto it = s.given.find(q.id);
        if (it != s.given.end()) out.push_back(it->second);
        return;
    }
    if (q.id > s.next) {                       // one before it is still on its way
        ++tally.early;
        if (q.id - s.next < kAhead) s.early[q.id] = q;
        return;
    }
    Request now = q;
    for (;;) {
        if (!afford(price(now.ask))) return;
        s.next = now.id + 1;
        s.early.erase(now.id);
        const Answer a = answer(now);
        s.given[a.id] = a;
        // Longer than anybody can still be asking about.
        while (s.given.size() > 4 * kAhead) s.given.erase(s.given.begin());
        out.push_back(a);
        if (answered) answered(a);
        const auto it = s.early.find(s.next);
        if (it == s.early.end()) return;
        now = it->second;
        if (far_off && s.purse < price(now.ask)) return;       // it is asked again
        s.early.erase(it);
    }
}

void Host::forget(int player) {
    seats_.erase(player);
    names_.erase(player);
    night.rise(player);
    shut(player);
    if (logs_) logs_->forget(player);
    // Gone from the tiller, however they went: she lies where they were last seen to have her.
    const build::Raft* r = vessels_ ? vessels_->steered_by(player) : nullptr;
    if (!r || r->id == vessels_->aboard()) return;       // this machine's own player goes nowhere
    const uint32_t id = r->id;
    vessels_->let_go(player);
    if (helmed) helmed(id, 0);
}

Answer Host::answer(const Request& q) {
    Answer r;
    r.ask = q.ask;
    r.id = q.id;
    Body b;
    if (asked) asked(q);
    if (!valid(q)) r.why = Why::Malformed;
    else if (!body || !body(q.player, b)) r.why = Why::NoPlayer;
    else if (q.ask == Ask::Look) r.why = looks(q);          // from wherever they are
    else if (q.ask == Ask::Wake) r.why = wake(q);
    else if (q.ask == Ask::Judge) r.why = judge(q, b);
    else if (q.ask == Ask::Ping) { if (pinged) pinged(q.player, q.point); else r.why = Why::NotReady; }
    else if (q.ask == Ask::Helm) r.why = helm(q, b);        // to let go of it, from wherever
    else if (q.ask == Ask::Chest) r.why = chest(q, b);      // and to shut one
    else if (q.ask == Ask::Ram) r.why = ram(q, r);
    else if (q.ask == Ask::Hold && q.count == 0) r.why = logs_ ? logs_->hold(q, b.feet) : Why::NotReady;     // and of a log
    else if (q.ask >= Ask::Know && q.ask <= Ask::Got) r.why = story_ ? story_->serve(q, b.at) : Why::NotReady;
    // What they say of where their own hand is, against where they were last seen.
    else if (off(q.from, b.at) > kBehind + 2.0f) r.why = Why::OutOfReach;
    else switch (q.ask) {
        case Ask::StrikeCreature: r.why = strike_creature(q, b, r); break;
        case Ask::StrikeWood:     r.why = strike_wood(q, b, r); break;
        case Ask::StrikeSapling:  r.why = strike_sapling(q, b, r); break;
        case Ask::StrikeOre:      r.why = strike_ore(q, b, r); break;
        case Ask::StrikePiece:    r.why = strike_piece(q, b, r); break;
        case Ask::Dig:            r.why = dig(q, b, r); break;
        case Ask::Place:          r.why = place(q, b, r); break;
        case Ask::TakeDown:       r.why = take_down(q, b, r); break;
        case Ask::PickUp:         r.why = pick_up(q, b, r); break;
        case Ask::Take:           r.why = take(q, b, r); break;
        case Ask::PickPlant:      r.why = pick_plant(q, b, r); break;
        case Ask::TakeRound:      r.why = take_round(q, b, r); break;
        case Ask::TakeGrave:      r.why = take_grave(q, b, r); break;
        case Ask::SetDown:        r.why = set_down(q, b, r); break;
        case Ask::Toss:           r.why = toss(q, b, r); break;
        case Ask::StorePut: case Ask::StoreTake: case Ask::StoreMove: r.why = store(q, r); break;
        case Ask::Draw:
            if (!sim_->items) r.why = Why::NotReady;
            else if (!stores_draw(*builds_, *sim_->items, b.at, draws_from(), q.player, q.stacks)) r.why = Why::NotThere;
            break;
        case Ask::Fire:           r.why = fire(q, b, r); break;
        case Ask::CookTake: case Ask::CookPut: r.why = cook(q, b, r); break;
        case Ask::Grave:          r.why = grave(q, b, r); break;
        case Ask::Throw:          r.why = throws(q, b, r); break;
        case Ask::Sleep:          r.why = sleep(q, b); break;
        case Ask::Shove:          r.why = shove(q, b); break;
        case Ask::Haul:           r.why = haul(q, b, r); break;
        case Ask::Hold:           r.why = logs_ ? logs_->hold(q, b.feet) : Why::NotReady; break;
        case Ask::Lean:           r.why = logs_ ? logs_->lean(q, b.feet) : Why::NotReady; break;
        case Ask::Look: case Ask::Wake: case Ask::Judge: case Ask::Ping: case Ask::Helm: case Ask::Chest: case Ask::Ram:
        case Ask::Know: case Ask::Talk: case Ask::Heard: case Ask::Visited: case Ask::Site: case Ask::Got: case Ask::kCount: r.why = Why::Malformed; break;
    }
    r.ok = r.why == Why::None;
    ++(r.ok ? tally.done : tally.refused);
    if (did) did(q, r);
    return r;
}

bool Host::crowded(size_t more) const { return limits.lying > 0 && world_->drops().drops().size() + more > size_t(limits.lying); }

bool Host::reaches(const Request& q, const float at[3], float reach) const { return off(q.from, at) <= reach; }

float Host::longest() const {
    float m = 3.0f;
    if (sim_->items) for (int i = 0; i < sim_->items->size(); ++i) m = (std::max)(m, (*sim_->items)[i].tool.reach_m);
    return m + 0.5f;                           // the head of whatever is swung
}

void Host::carry(float dt, const std::vector<Drops::Target>& to, const std::function<void(int, const Event&)>& tell) {
    Drops& D = world_->drops();
    if (!D.ready() || D.pulling() == 0) return;
    std::vector<Drops::Arrival> got;
    D.pulls(dt, to, got);
    for (const Drops::Arrival& a : got) {
        Event e;
        e.tell = Tell::Arrived;
        e.drop = a.id;
        e.item = sim_->items ? sim_->items->find(a.item) : -1;
        e.count = a.count;
        e.by = uint8_t(a.by);
        if (e.item < 0) D.let_fall(a.id);      // nothing anybody can carry
        else tell(a.player, e);
    }
}

// --- blows --------------------------------------------------------------------------

Why Host::strike_creature(const Request& q, const Body& b, Answer& r) {
    const mobs::Mob* m = sim_->creatures_ok ? sim_->creatures.find_live(uint32_t(q.target)) : nullptr;
    if (!m || q.target > 0xFFFFFFFFull || (q.serial && q.serial != m->serial)) return Why::NotThere;
    if (!reaches(q, q.point, q.thrown ? kThrownFar : longest())) return Why::OutOfReach;
    // ... and it is about where they struck it.
    float rad = 0.4f, tall = 1.8f;
    mobs::body_capsule(sim_->table.kinds[size_t(m->kind)].size, rad, tall);
    const float y = (std::max)(m->pos[1], (std::min)(m->pos[1] + tall, q.point[1]));
    const float near_it[3] = {m->pos[0], y, m->pos[2]};
    if (off(q.point, near_it) > rad + 1.5f + kMoved) return Why::OutOfReach;
    Simulation::Strike s;
    s.id = m->id;
    s.by = q.player;
    s.damage = q.damage;
    s.types = q.types;
    s.poise = q.poise;
    s.sneak_mult = q.sneak_mult;
    for (int c = 0; c < kConditions; ++c) s.builds[c] = q.builds[c];
    for (int k = 0; k < 3; ++k) { s.point[k] = q.point[k]; s.dir[k] = q.dir[k]; s.from[k] = b.feet[k]; }
    const Simulation::Struck did = sim_->strike(s);
    r.npc = did.npc;
    r.sneak = did.sneak;
    r.died = did.died;
    r.through = did.through;
    return did.landed ? Why::None : Why::Refused;
}

Why Host::strike_wood(const Request& q, const Body&, Answer& r) {
    if (!reaches(q, q.point, longest())) return Why::OutOfReach;
    std::vector<TreeFelling::WoodShape> near_it;
    sim_->felling.wood_near(q.point, kMoved, near_it);
    for (const TreeFelling::WoodShape& w : near_it) {
        if (w.piece != q.piece || w.key != q.target) continue;
        TreeFelling::Blow d;
        r.result = sim_->felling.chop_wood(w, frame_time ? frame_time() : 0.0f, q.damage, &d, q.tier);
        r.piece = d.piece;
        r.tree = d.tree;
        r.stage = d.stage;
        r.hits = d.hits;
        r.need = d.need;
        r.wood = d.wood;
        r.need_tier = d.need_tier;
        return r.result == TreeFelling::kChopNothing ? Why::NotThere : Why::None;
    }
    return Why::NotThere;
}

Why Host::strike_sapling(const Request& q, const Body&, Answer& r) {
    Forage& F = world_->forage();
    if (!F.ready() || !reaches(q, q.point, longest())) return Why::OutOfReach;
    const double now = world_->game_time();
    std::vector<Forage::StrikeShape> near_it;
    F.strike_shapes(q.point, kMoved, now, near_it);
    int species = -1;
    for (const Forage::StrikeShape& s : near_it) if (s.id == q.target) species = s.species;
    if (species < 0) return Why::NotThere;
    // It shakes the way the blow drove it (ForageRenderer's sway).
    const Forage::Strike s = F.strike(uint32_t(q.target), now, q.dir[0], q.dir[2]);
    if (s.gives <= 0) return Why::NotThere;
    r.gone = s.gone;
    // Each wood is ONE BRANCH on the ground (Drops::Shape::Branch: never merged
    // into a pile), at the sapling's foot on the swinger's side, each blow's
    // turned and set a little apart from the last.
    const std::string& item = F.species(species).item;
    if (!world_->drops().ready()) {            // --no-drops: straight into the bag
        const int it = sim_->items ? sim_->items->find(item) : -1;
        if (it >= 0) r.gives.push_back({it, s.gives, 0.0f});
        return Why::None;
    }
    float to[2] = {-q.dir[0], -q.dir[2]};
    const float tl = std::sqrt(to[0] * to[0] + to[1] * to[1]);
    if (tl > 1e-4f) { to[0] /= tl; to[1] /= tl; }
    for (int k = 0; k < s.gives; ++k) {
        const float a = 1.1f * float(s.blows * 3 + k) - 1.1f;   // fan out round the player's side
        const float ca = std::cos(a * 0.6f), sa = std::sin(a * 0.6f);
        const float ox = to[0] * ca - to[1] * sa, oz = to[0] * sa + to[1] * ca;
        const float at[3] = {s.pos[0] + ox * 0.7f, s.pos[1], s.pos[2] + oz * 0.7f};
        world_->drops().add(item, 1, at, now, Drops::Shape::Branch);
    }
    return Why::None;
}

// An ORE NODE (engine/rocks/mining.h; ADR-015 decision 5). Every health / chunks of
// damage breaks a chunk off, which THROWS its ore back towards the miner, and the
// node is drawn and collided smaller; the last chunk takes it, for good. What it
// wants of the miner (a gift) is their machine's to have asked.
Why Host::strike_ore(const Request& q, const Body&, Answer& r) {
    const worldgen::RockInstance* found = nullptr;
    for (const worldgen::RockInstance& k : world_->rock_field().rocks()) if (k.id == q.target) { found = &k; break; }
    if (!found) return Why::NotThere;
    const worldgen::RockInstance rock = *found;   // the list changes as it is mined
    const std::vector<RockKindLook>& looks = sim_->props.rock_looks;
    if (size_t(rock.kind) >= looks.size() || looks[size_t(rock.kind)].item.empty()) return Why::Refused;
    const RockKindLook& k = looks[size_t(rock.kind)];
    const float mid[3] = {rock.x, rock.y, rock.z};
    if (!reaches(q, q.point, longest()) || off(q.point, mid) > 1.5f * rock.size + kMoved) return Why::OutOfReach;
    if (q.tier < k.tool_tier) return Why::Refused;
    // Health and chunks from the node's WHOLE size: the field draws it smaller as
    // it is mined.
    const float size0 = rock.size / RockField::mined_scale(mining_->left(rock.id));
    const float health = Mining::node_health(k, size0);
    const Mining::Strike st = mining_->strike(rock.id, health, Mining::node_chunks(k, size0), q.damage);
    for (int c = st.broken_from; c < st.broken_to; ++c) {
        // Out of the face towards the miner, up, and a little to one side of its
        // own, from the node's id and the chunk.
        const float side = float(int((rock.id >> (c * 3)) & 7u) - 3) * 0.25f;
        const float pos[3] = {q.point[0] - q.dir[0] * 0.35f, q.point[1] + 0.25f, q.point[2] - q.dir[2] * 0.35f};
        const float vel[3] = {-q.dir[0] * 2.2f + q.dir[2] * side, 3.2f + 0.2f * float(c & 1), -q.dir[2] * 2.2f - q.dir[0] * side};
        const float spin[3] = {5.0f, 3.0f * side, 4.0f};
        if (sim_->items && sim_->items->find(k.item) >= 0)
            world_->drops().throw_out(k.item, Mining::chunk_yield(k, rock.id, c), pos, vel, spin, world_->game_time());
    }
    r.broken = st.broken_to - st.broken_from;
    world_->rock_field().set_mined(rock.id, st.left);
    world_->rock_field().commit_drops();
    if (st.gone && sim_->nav_ok) {
        const float e = rock.size + 2.0f;
        const float lo[3] = {mid[0] - e, mid[1] - e, mid[2] - e}, hi[3] = {mid[0] + e, mid[1] + e, mid[2] + e};
        sim_->nav.invalidate_box(lo, hi);
    }
    r.gone = st.gone;
    r.whole = health;
    r.left = health - mining_->taken(rock.id);
    return Why::None;
}

Why Host::strike_piece(const Request& q, const Body&, Answer& r) {
    const build::Placed* p = q.target <= 0xFFFFFFFFull ? builds_->find(uint32_t(q.target)) : nullptr;
    if (!p) return Why::NotThere;
    if (!reaches(q, q.point, longest())) return Why::OutOfReach;
    std::vector<build::Structures::AimBox> near_it;
    builds_->boxes_in_reach(q.point, 1.0f, near_it);
    bool there = false;
    for (const build::Structures::AimBox& x : near_it) there = there || x.id == p->id;
    if (!there) return Why::OutOfReach;
    r.whole = p->health;
    r.left = p->health - q.damage;
    r.gone = sim_->take_blow(uint32_t(q.target), q.damage);
    return Why::None;
}

// --- the ground -----------------------------------------------------------------------

Why Host::dig(const Request& q, const Body&, Answer& r) {
    if (!sim_->items || !sim_->items->valid(q.item)) return Why::Refused;
    const player::ItemDef& d = (*sim_->items)[q.item];
    const player::ToolStats& t = d.tool;
    const bool pick = d.use == player::ToolUse::Pick && t.dig_depth_m > 0.0f;
    if (!pick && (d.use != player::ToolUse::Dig || !limits.tools)) return Why::Refused;
    if (!reaches(q, q.point, pick ? t.reach_m + t.dig_radius_m + 1.0f : 2.0f * kDigFar)) return Why::OutOfReach;
    float depth = 0.0f, radius = q.radius;
    if (pick) {
        // THE LIMIT IS ON THE FLOOR: a point at depth d taken with a sphere of
        // radius r leaves it at d + r.
        radius = t.dig_radius_m;
        if (q.fill) return Why::Refused;
        depth = world_->original_depth(q.point, (std::max)(t.dig_depth_m - t.dig_radius_m, t.dig_item.empty() ? 0.0f : t.dig_below_m));
        if (depth + t.dig_radius_m > t.dig_depth_m + 1e-3f) return Why::TooDeep;
    }
    const size_t before = world_->edits().edited_voxels();
    const bool dug = world_->dig(q.point[0], q.point[1], q.point[2], radius, q.fill ? 4.0f : -4.0f, 1);
    // Newly owned points only: a re-dig of the same spot writes none.
    r.voxels = int(world_->edits().edited_voxels() - before);
    if (dug && sim_->nav_ok) {
        const float e = radius + kEditBand + 0.5f;
        const float lo[3] = {q.point[0] - e, q.point[1] - e, q.point[2] - e}, hi[3] = {q.point[0] + e, q.point[1] + e, q.point[2] + e};
        sim_->nav.invalidate_box(lo, hi);
    }
    // THE YIELD: only a point this dig newly took, and only past the soil.
    if (pick && r.voxels > 0 && !t.dig_item.empty() && depth >= t.dig_below_m - 1e-3f && sim_->items->find(t.dig_item) >= 0) {
        const int vx = int(std::lround(q.point[0] / kEditVoxel));
        const int vy = int(std::lround(q.point[1] / kEditVoxel));
        const int vz = int(std::lround(q.point[2] / kEditVoxel));
        const uint64_t key = (uint64_t(uint32_t(vx)) * 0x9E3779B1ull) ^ (uint64_t(uint32_t(vy)) * 0x85EBCA77ull << 21) ^
                             (uint64_t(uint32_t(vz)) * 0xC2B2AE3Dull << 42) ^ (uint64_t(world_->ground().field_id()) << 7);
        if (chance_of(key) < t.dig_chance) {
            // Out of the face they say they hit, if that is by the hole at all.
            const float* face = off(q.hit, q.point) <= kMoved ? q.hit : q.point;
            const float pos[3] = {face[0] - q.dir[0] * 0.3f, face[1] + 0.3f, face[2] - q.dir[2] * 0.3f};
            const float vel[3] = {-q.dir[0] * 1.8f, 3.0f, -q.dir[2] * 1.8f};
            const float spin[3] = {4.0f, 2.0f, 3.0f};
            world_->drops().throw_out(t.dig_item, 1, pos, vel, spin, world_->game_time());
            r.broken = 1;
        }
    }
    return Why::None;
}

// --- what is built -----------------------------------------------------------------------

Why Host::place(const Request& q, const Body& b, Answer& r) {
    const build::PieceTable* t = builds_->table();
    if (!t || q.type >= t->size()) return Why::Refused;
    if ((*t)[q.type].is_vessel()) return launch(q, b, r);
    const int recipe = sim_->recipe_of(q.type);
    if (recipe < 0) return Why::Refused;
    if (!reaches(q, q.point, kBuildReach + kPieceSpan)) return Why::OutOfReach;
    const player::RecipeDef& d = (*sim_->recipes)[recipe];
    int level = 0;
    if (!d.station.empty() && (!builds_->station_for(d.station, b.at, q.point, level) || level < d.station_level)) return Why::NoStation;
    const float turn[4] = {0.0f, q.turn[0], 0.0f, q.turn[1]};
    const bool grounded = build::stands_on(q.point[1], world_->ground_below(q.point[0], q.point[2], q.point[1] + 2.0f));
    std::vector<uint32_t> touch;
    builds_->touching(q.type, q.point, turn, touch);
    if (!grounded && touch.empty()) return Why::NoSupport;
    // The very same thing in the very same place is there already.
    for (uint32_t id : touch) {
        const build::Placed* p = builds_->find(id);
        if (p && int(p->type) == int(q.type) && off(p->pos, q.point) < 0.02f && std::fabs(p->rot[1] * turn[1] + p->rot[3] * turn[3]) > 0.9999f) return Why::Taken;
    }
    if (limits.pieces > 0 && int(builds_->pieces().size()) >= limits.pieces) return Why::Full;
    if (limits.pieces_near > 0) {
        int n = 0;
        for (const build::Placed& p : builds_->pieces()) n += std::fabs(p.pos[0] - q.point[0]) < 4.0f && std::fabs(p.pos[1] - q.point[1]) < 4.0f && std::fabs(p.pos[2] - q.point[2]) < 4.0f ? 1 : 0;
        if (n >= limits.pieces_near) return Why::Full;
    }
    // What the bag had not got, out of the chests by them.
    const auto chests = [&](bool look) { return q.stacks.empty() || (sim_->items && stores_draw(*builds_, *sim_->items, b.at, draws_from(), q.player, q.stacks, look)); };
    if (!chests(true)) return Why::NotThere;
    r.target = builds_->place(q.type, q.point, turn, world_->game_time(), grounded);
    if (r.target) chests(false);
    if (r.target && placed) placed(q.player, q.type, q.point);
    return r.target ? Why::None : Why::Refused;
}

Why Host::take_down(const Request& q, const Body&, Answer& r) {
    const uint32_t id = uint32_t(q.target);
    const build::Placed* p = q.target <= 0xFFFFFFFFull ? builds_->find(id) : nullptr;
    if (!p) return Why::NotThere;
    if (!reaches(q, p->pos, kBuildReach + kPieceSpan)) return Why::OutOfReach;
    if (p->world) return Why::NotYours;
    if (p->used_by != 0 && p->used_by != q.player) return Why::Taken;
    cost_of(int(p->type), sim_->fuel_left(id), r);
    sim_->spill(id);                           // what was on a spit goes down beside it
    builds_->remove(id);
    return Why::None;
}

// By what it is, not by who put it up or when: a save does not say. A fire gives back what
// is left of its fuel, not what it cost.
void Host::cost_of(int type, float fuel, Answer& r) const {
    const int recipe = sim_->recipe_of(type);
    if (recipe < 0 || !sim_->items) return;
    const player::RecipeDef& d = (*sim_->recipes)[recipe];
    for (size_t c = 0; c < d.cost.size(); ++c) {
        const int n = sim_->returned(d, c, fuel), item = sim_->items->find(d.cost[c].item);
        if (n > 0 && item >= 0) r.gives.push_back({item, n, 0.0f});
    }
}

// --- vessels ------------------------------------------------------------------------------

// LAUNCHED where a ghost of her was green (Placement::solve_water): on the water, with
// enough of it under her and a bench in reach, and not on top of another.
Why Host::launch(const Request& q, const Body& b, Answer& r) {
    const build::PieceDef& d = (*builds_->table())[q.type];
    const int recipe = sim_->recipe_of(q.type);
    if (!vessels_ || recipe < 0) return Why::Refused;
    const float sea = world_->ground().params().sea_level;
    if (!reaches(q, q.point, kBuildReach + 4.0f + kPieceSpan)) return Why::OutOfReach;
    if (std::fabs(q.point[1] - sea) > 0.1f) return Why::NoSupport;
    const float at[3] = {q.point[0], sea, q.point[2]}, yaw = 2.0f * std::atan2(q.turn[0], q.turn[1]);
    const float s = std::sin(yaw), c = std::cos(yaw), w = 0.5f * d.w, l = 0.5f * d.h;
    const float under[5][2] = {{0, 0}, {-w, -l}, {w, -l}, {-w, l}, {w, l}};
    for (const auto& p : under) {
        const float x = at[0] + p[0] * c + p[1] * s, z = at[2] - p[0] * s + p[1] * c;
        if (world_->ground_below(x, z, sea + 2.0f) > sea - d.vessel.min_depth_m + 0.01f) return Why::NoSupport;
    }
    int level = 0;
    const std::string& station = (*sim_->recipes)[recipe].station;
    if (!station.empty() && !builds_->station_for(station, b.at, at, level)) return Why::NoStation;
    for (const build::Raft& o : vessels_->list()) {
        const float by[3] = {at[0], o.pos[1], at[2]};      // nor under one that is still falling in
        if (!o.sinking && vessels_->hull_distance(o, by) < 0.3f) return Why::Taken;
    }
    r.target = vessels_->add(q.type, at, yaw);
    vessels_->drop(r.target);              // she falls in: build/raft.h
    return r.target ? Why::None : Why::Refused;
}

// THE TILLER, taken and given back. While it is theirs she goes where their machine says
// (decision 1); before and after, where this one does.
Why Host::helm(const Request& q, const Body& b) {
    const build::Raft* v = vessels_ && q.target <= 0xFFFFFFFFull ? vessels_->find(uint32_t(q.target)) : nullptr;
    if (!v) return Why::NotThere;
    const uint32_t id = v->id;
    if (q.count == 0) {
        if (v->helm != q.player) return Why::NotYours;
        // Believed, if it is somewhere near where they last had her.
        float at[3];
        build::Rafts::place(*v, at);
        const float yaw = 2.0f * std::atan2(q.turn[0], q.turn[1]), vel[2] = {q.vel[0], q.vel[2]}, none[2] = {0.0f, 0.0f};
        const bool near_it = std::hypot(q.point[0] - at[0], q.point[2] - at[1]) < 20.0f;
        const float to[3] = {q.point[0], q.point[2], yaw};
        vessels_->release(id, q.player, near_it ? to : at, near_it ? vel : none, q.tier);
        if (helmed) helmed(id, 0);
        return Why::None;
    }
    if (v->sinking) return Why::NotThere;
    if (v->helm != 0 && v->helm != q.player) return Why::Taken;
    if (off(q.from, b.at) > kBehind + 2.0f || vessels_->hull_distance(*v, q.from) > (*builds_->table())[v->type].vessel.board_m + kBehind) return Why::OutOfReach;
    if (const build::Raft* other = vessels_->steered_by(q.player))
        if (other->id != id) {
            const uint32_t left = other->id;
            vessels_->let_go(q.player);
            if (helmed) helmed(left, 0);
        }
    if (!vessels_->take_helm(id, q.player)) return Why::Refused;
    if (helmed) helmed(id, q.player);
    return Why::None;
}

// THEY LEAN ON HER, for a moment: it is asked again for as long as they do. No harder than
// anybody can, and not at all while she is steered.
Why Host::shove(const Request& q, const Body& b) {
    const build::Raft* v = vessels_ && q.target <= 0xFFFFFFFFull ? vessels_->find(uint32_t(q.target)) : nullptr;
    if (!v || v->sinking) return Why::NotThere;
    if (v->helm != 0) return Why::Taken;
    if (vessels_->hull_distance(*v, b.at) > 1.0f + kMoved) return Why::OutOfReach;
    const float n = (std::min)(q.damage, (*builds_->table())[v->type].vessel.push_n);
    const float f[2] = {q.dir[0] * n, q.dir[2] * n};
    vessels_->shove(v->id, q.player, f, 0.2f);
    return Why::None;
}

// SHE HAS STRUCK LAND, as they saw at the tiller: what it does to her is worked out here,
// from no more speed than she can have.
Why Host::ram(const Request& q, Answer& r) {
    const build::Raft* v = vessels_ && q.target <= 0xFFFFFFFFull ? vessels_->find(uint32_t(q.target)) : nullptr;
    if (!v || v->sinking) return Why::NotThere;
    if (v->helm != q.player) return Why::NotYours;
    const uint32_t id = v->id;
    const build::PieceDef& d = (*builds_->table())[v->type];
    const build::VesselDef& V = d.vessel;
    // Her corners go faster than she does while she turns.
    const float speed = (std::min)(q.damage, 1.1f * V.max_speed + 0.5f * d.h * V.turn_max);
    if (vessels_->hull_distance(*v, q.point) > kBehind + V.max_speed) return Why::OutOfReach;
    if (speed <= V.ram_safe_ms || v->ram_cd > 0.0f) return Why::NotReady;
    const float damage = (speed - V.ram_safe_ms) * V.ram_damage;
    // A little under her own, which has let this one be told of.
    vessels_->find(id)->ram_cd = 0.7f * V.ram_cooldown_s;
    r.whole = d.health;
    r.left = (std::max)(0.0f, v->health - damage);
    if (vessels_->damage(id, damage) && helmed) helmed(id, 0);
    if (rammed) rammed(id, q.point, damage);
    return Why::None;
}

// TAKEN OUT OF THE WATER, for all she cost, but not from under anybody.
Why Host::haul(const Request& q, const Body&, Answer& r) {
    const build::Raft* v = vessels_ && q.target <= 0xFFFFFFFFull ? vessels_->find(uint32_t(q.target)) : nullptr;
    if (!v || v->sinking) return Why::NotThere;
    if (vessels_->hull_distance(*v, q.from) > kBuildReach + kBehind) return Why::OutOfReach;
    if (v->helm != 0 || (crewed && crewed(v->id, q.player))) return Why::Taken;
    cost_of(v->type, -1.0f, r);
    vessels_->remove(v->id);
    return Why::None;
}

// --- what lies about ----------------------------------------------------------------------

Why Host::pick_up(const Request& q, const Body& b, Answer& r) {
    for (const Drops::Drop& d : world_->drops().drops()) {
        if (d.id != q.target) continue;
        // Their body is where it flies to, so that is what it must be near.
        if (off(q.point, b.at) > kBehind || off(d.pos, b.at) > kGather + kBehind) return Why::OutOfReach;
        r.target = world_->drops().pull(d.id, q.count, q.point, Drops::PullBy(q.by), q.player);
        return r.target ? Why::None : Why::NotReady;     // somebody else's already, or going
    }
    return Why::NotThere;
}

// It has reached them, and this much of it fits. The rest falls beside them.
Why Host::take(const Request& q, const Body& b, Answer& r) {
    Drops& D = world_->drops();
    for (const Drops::Drop& d : D.drops()) {
        if (d.id != q.target) continue;
        if (!d.pulled || d.puller != q.player || !d.offered()) return Why::NotYours;
        const int item = sim_->items ? sim_->items->find(d.item) : -1, all = d.count;
        r.by = uint8_t(d.by);
        r.held = d.shape == Drops::Shape::Held && !d.tossed;
        r.again = d.tossed;
        const float wear = d.wear;
        float at[3];
        D.middle(d, at);
        const int n = q.count > 0 && item >= 0 ? D.take(uint32_t(q.target), (std::min)(q.count, all)) : 0;
        if (n < all) D.let_fall(uint32_t(q.target), at, b.radius);
        if (n > 0) r.gives.push_back({item, n, wear});
        return n > 0 ? Why::None : Why::Full;
    }
    return Why::NotThere;
}

Why Host::pick_plant(const Request& q, const Body&, Answer& r) {
    Forage& F = world_->forage();
    if (!F.ready() || !sim_->items) return Why::NotReady;
    for (const worldgen::ForageInstance& f : F.plants()) {
        if (f.id != q.target) continue;
        const float at[3] = {f.x, f.y, f.z};
        if (!reaches(q, at, kUseReach + 1.0f + kMoved)) return Why::OutOfReach;
        const int item = sim_->items->find(F.species(f.species).item);
        if (item < 0) return Why::Refused;
        const int n = F.pick(uint32_t(q.target), world_->game_time());
        if (n <= 0) return Why::NotReady;      // picked already, or a kind that is struck
        r.gives.push_back({item, n, 0.0f});
        return Why::None;
    }
    return Why::NotThere;
}

Why Host::take_round(const Request& q, const Body&, Answer& r) {
    std::vector<TreeFelling::Shape> logs;
    sim_->felling.shapes(logs);
    const int item = sim_->items ? sim_->items->find(sim_->felling.tuning().wood_item) : -1;
    for (const TreeFelling::Shape& s : logs) {
        if (!s.capsule || s.id != q.target) continue;
        if (item < 0) return Why::Refused;
        if (!reaches(q, s.a, kUseReach + 1.5f + kMoved)) return Why::OutOfReach;
        const int n = sim_->felling.take_wood(q.target);
        if (n <= 0) return Why::NotReady;      // a log, not a round of one
        r.gives.push_back({item, n, 0.0f});
        return Why::None;
    }
    return Why::NotThere;
}

// A GRAVE gives up what they have room for, which their machine has worked out; all
// of it is in there or none goes.
Why Host::take_grave(const Request& q, const Body&, Answer& r) {
    Drops& D = world_->drops();
    const Drops::Drop* g = nullptr;
    for (const Drops::Drop& d : D.drops()) if (d.id == q.target && d.shape == Drops::Shape::Grave) g = &d;
    if (!g || !sim_->items) return Why::NotThere;
    if (!reaches(q, g->pos, kUseReach + 1.0f + kBehind)) return Why::OutOfReach;
    std::vector<player::Carried> left = D.grave_contents(uint32_t(q.target));
    // An item the table has lost goes with it.
    left.erase(std::remove_if(left.begin(), left.end(), [&](const player::Carried& c) { return sim_->items->find(c.item) < 0; }), left.end());
    for (const Stack& s : q.stacks) {
        bool found = false;
        for (player::Carried& c : left) {
            if (found || !sim_->items->valid(s.item) || c.item != (*sim_->items)[s.item].id || c.count < s.count || c.wear != s.wear) continue;
            c.count -= s.count;
            found = true;
        }
        if (!found) return Why::NotThere;      // somebody has been at it since
    }
    D.set_grave_contents(uint32_t(q.target), left);
    r.gives = q.stacks;
    return Why::None;
}

// What an answer brought and the bag had no room left for.
Why Host::set_down(const Request& q, const Body& b, Answer&) {
    if (!world_->drops().ready() || !sim_->items) return Why::NotReady;
    if (off(q.point, b.at) > kGather + kBehind) return Why::OutOfReach;
    if (crowded(q.stacks.size())) return Why::Full;
    for (const Stack& s : q.stacks) if (!sim_->items->valid(s.item)) return Why::Refused;
    for (const Stack& s : q.stacks) {
        const std::string& item = (*sim_->items)[s.item].id;
        if (s.wear <= 0.0f && !world_->drops().lasts(item)) { world_->drops().add(item, s.count, q.point, world_->game_time()); continue; }
        const float still[3] = {0.0f, 0.5f, 0.0f};      // never into a pile of others
        world_->drops().toss(item, s.count, s.wear, q.point, still, 0, world_->game_time());
    }
    return Why::None;
}

// Out of their bag on purpose. Nobody is hurt by it, and it jumps back to nobody.
Why Host::toss(const Request& q, const Body& b, Answer& r) {
    if (!world_->drops().ready() || !sim_->items) return Why::NotReady;
    const Stack& s = q.stacks[0];
    const float none[3] = {0, 0, 0};
    if (q.stacks.size() != 1 || !sim_->items->valid(s.item) || s.count > (*sim_->items)[s.item].stack || off(q.vel, none) > 8.0f) return Why::Refused;
    if (off(q.point, b.at) > kUseReach + kBehind) return Why::OutOfReach;
    if (crowded(1)) return Why::Full;
    r.target = world_->drops().toss((*sim_->items)[s.item].id, s.count, s.wear, q.point, q.vel, q.player, world_->game_time());
    return r.target ? Why::None : Why::Refused;
}

// A CHEST is anybody's who can reach it, and one person's while they have it open.
Why Host::chest(const Request& q, const Body& b) {
    const uint32_t id = uint32_t(q.target);
    const build::Placed* p = q.target <= 0xFFFFFFFFull ? builds_->find(id) : nullptr;
    if (!p || !(*builds_->table())[int(p->type)].stores()) return Why::NotThere;
    if (q.count == 0) {
        if (p->used_by != q.player) return Why::NotYours;
        shut(q.player);
        return Why::None;
    }
    if (p->used_by != 0 && p->used_by != q.player) return Why::Taken;
    if (off(q.from, b.at) > kBehind + 2.0f || !reaches(q, p->pos, kUseReach + 1.5f + kBehind)) return Why::OutOfReach;
    if (p->used_by == 0) shut(q.player);                   // one at a time
    builds_->set_used(id, q.player);
    open_[id] = {q.player, kChestSilent};
    return Why::None;
}

void Host::shut(int player) {
    for (auto it = open_.begin(); it != open_.end();) {
        if (it->second.player != player) { ++it; continue; }
        const build::Placed* p = builds_->find(it->first);
        if (p && p->used_by == player) builds_->set_used(it->first, 0);
        it = open_.erase(it);
    }
}

void Host::tend(float dt) {
    for (auto it = open_.begin(); it != open_.end();) {
        Open& o = it->second;
        const build::Placed* p = builds_->find(it->first);
        // Broken, or another world loaded in the meantime.
        if (!p || p->used_by != o.player) { it = open_.erase(it); continue; }
        Body b;
        o.left -= dt;
        if (o.left > 0.0f && body && body(o.player, b) && off(p->pos, b.feet) < kUseReach + 1.5f + 2.0f * kBehind) { ++it; continue; }
        builds_->set_used(it->first, 0);
        it = open_.erase(it);
    }
}

Why Host::store(const Request& q, Answer& r) {
    const build::Placed* p = q.target <= 0xFFFFFFFFull ? builds_->find(uint32_t(q.target)) : nullptr;
    if (!p || !(*builds_->table())[int(p->type)].stores()) return Why::NotThere;
    if (!sim_->items) return Why::NotReady;
    if (p->used_by != q.player) return Why::Taken;         // theirs to have opened first
    if (!reaches(q, p->pos, kUseReach + 1.5f + kBehind)) return Why::OutOfReach;
    const int slots = (*builds_->table())[int(p->type)].store_slots;
    Store s = p->store;
    if (q.ask == Ask::StoreMove) {
        if (!store_move(s, slots, *sim_->items, q.slot, q.into, q.count)) return Why::Refused;
    } else if (q.stacks.size() != 1) {
        return Why::Malformed;
    } else if (q.ask == Ask::StorePut) {
        if (!store_put(s, slots, *sim_->items, q.slot, q.stacks[0], r.gives)) { r.gives.clear(); return Why::Full; }
    } else {
        if (!store_take(s, *sim_->items, q.slot, q.stacks[0])) return Why::NotThere;      // somebody has been at it since
        r.gives = q.stacks;
    }
    builds_->set_store(p->id, std::move(s));
    return Why::None;
}

float Host::draws_from() const {
    const float m = builds_->table() ? builds_->table()->craft_from_m() : 0.0f;
    return m > 0.0f ? m + kBehind : 0.0f;
}

// --- fires --------------------------------------------------------------------------------

Why Host::fire(const Request& q, const Body&, Answer& r) {
    const uint32_t id = uint32_t(q.target);
    const build::Placed* p = q.target <= 0xFFFFFFFFull ? builds_->find(id) : nullptr;
    if (!p || !(*builds_->table())[int(p->type)].fuelled()) return Why::NotThere;
    if (!reaches(q, p->pos, kUseReach + 1.5f + kBehind)) return Why::OutOfReach;
    const double now = world_->game_time();
    if (p->out && !p->world && world_->rain_falling() > kRainMin && !sim_->cover_of(*p).ok()) return Why::Rain;
    if (builds_->relight(id, now)) { r.result = kFireRelit; return Why::None; }   // the rain put it out: its wood is still in it
    if (q.count <= 0) return Why::NoFuel;
    const bool was_out = builds_->fuel_left(id, now) <= 0.0f;
    if (builds_->add_fuel(id, now, 1) <= 0) return Why::Full;
    r.result = was_out ? kFireCaught : kFireFed;
    return Why::None;
}

Why Host::cook(const Request& q, const Body&, Answer& r) {
    const uint32_t id = uint32_t(q.target);
    const build::Placed* p = q.target <= 0xFFFFFFFFull ? builds_->find(id) : nullptr;
    if (!p || !(*builds_->table())[int(p->type)].cooks() || !sim_->items) return Why::NotThere;
    if (!reaches(q, p->pos, kUseReach + 1.5f + kBehind)) return Why::OutOfReach;
    if (q.ask == Ask::CookTake) {
        const std::string done = builds_->cook_take(id);
        if (done.empty()) return Why::NotReady;
        const int item = sim_->items->find(done);
        if (item < 0) return Why::Refused;
        r.gives.push_back({item, 1, 0.0f});
        return Why::None;
    }
    if (!sim_->items->valid(q.item)) return Why::Refused;
    if ((*builds_->table())[int(p->type)].cook_rule((*sim_->items)[q.item].id) < 0) return Why::Refused;
    if (builds_->cook_put(id, (*sim_->items)[q.item].id) < 0) return Why::Full;
    r.lit = builds_->cook_fire(*p);
    return Why::None;
}

Why Host::looks(const Request& q) {
    if (!look || !sim_->items) return Why::NotReady;
    if (!wearable(q.person, *sim_->items)) return Why::Refused;
    PersonState is = q.person;
    if (named) { const std::string n = named(q.player); if (!n.empty()) is.name = n; }
    names_[q.player] = is.name;
    look(q.player, is, q.when);
    return Why::None;
}

// THEY WOKE THERE, their own machine says. It may say so of a bed that stands, or of the
// start of the world, and of nowhere else.
Why Host::wake(const Request& q) {
    if (!woke) return Why::NotReady;
    night.rise(q.player);
    if (q.target == 0) {
        if (off(q.point, start) > kWakesWithin) return Why::OutOfReach;
    } else {
        const build::Placed* p = q.target <= 0xFFFFFFFFull ? builds_->find(uint32_t(q.target)) : nullptr;
        if (!p || !(*builds_->table())[int(p->type)].bed) return Why::NotThere;
        if (off(q.point, p->pos) > kWakesWithin) return Why::OutOfReach;
    }
    woke(q.player, q.point);
    return Why::None;
}

// THEY LIE DOWN, or get up. Whose bed it is they know themselves, as whose bag; that it is
// one, that nobody else is in it and that it can be slept in now is looked at here.
Why Host::sleep(const Request& q, const Body& b) {
    if (q.target == 0) night.rise(q.player);           // wherever they say it puts them
    if (off(q.point, b.at) > kUseReach + kBehind) return Why::OutOfReach;
    if (q.target != 0) {
        const build::Placed* p = q.target <= 0xFFFFFFFFull ? builds_->find(uint32_t(q.target)) : nullptr;
        if (!p || !(*builds_->table())[int(p->type)].bed) return Why::NotThere;
        if (!reaches(q, p->pos, kUseReach + 1.5f + kBehind) || off(q.point, p->pos) > kUseReach) return Why::OutOfReach;
        if (night.passing()) return Why::NotReady;
        const int whose = night.in(p->id);
        if (whose != 0 && whose != q.player) return Why::Taken;
        if (!can_sleep || !can_sleep(p->id)) return Why::Refused;
        night.lie(q.player, p->id);
    }
    if (woke) woke(q.player, q.point);
    return Why::None;
}

// A CREATURE'S BLOW CAME DUE AT THEM, and this is what it met on their own screen
// (decision 4). Only one that is waiting to hear is answered, once; a parry is worth what
// the thing they say they held up is, and somebody with nothing cannot have parried.
Why Host::judge(const Request& q, const Body& b) {
    const mobs::Combat::Met how = mobs::Combat::Met(q.by);
    if (q.target > 0xFFFFFFFFull) return Why::NotThere;
    float parry = 0.0f;
    if (how == mobs::Combat::Met::Parry) {
        if (!sim_->items || !sim_->items->valid(q.item)) return Why::Refused;
        const player::ItemDef& d = (*sim_->items)[q.item];
        const bool shield = d.kind == player::ItemKind::Wear && d.wear.slot == player::kWearShield;
        if (!shield && (d.kind != player::ItemKind::Tool || !player::swings(d.use) || d.thrown.has)) return Why::Refused;
        parry = shield ? d.wear.shield.guard.parry : d.tool.guard.parry;
    }
    return sim_->judged(uint32_t(q.target), q.serial, q.player, how, parry, b.feet) ? Why::None : Why::NotThere;
}

// THEY DIED, and what they had on them is their machine's to say. It is asked before the
// waking, so the host still has them where they fell.
Why Host::grave(const Request& q, const Body& b, Answer& r) {
    Drops& D = world_->drops();
    if (!D.ready() || !sim_->items) return Why::NotReady;
    if (off(q.point, b.at) > 4.0f * kBehind) return Why::OutOfReach;
    // Nobody dies twice in a few seconds.
    Seat& seat = seats_[q.player];
    if (seat.buried > 0.0f) return Why::NotReady;
    if (limits.graves > 0 && D.count_of(Drops::Shape::Grave) >= limits.graves) return Why::Full;
    seat.buried = 3.0f;
    std::vector<player::Carried> stuff;
    for (const Stack& s : q.stacks) {
        if (!sim_->items->valid(s.item)) return Why::Refused;
        stuff.push_back({(*sim_->items)[s.item].id, s.count, s.wear});
    }
    D.let_all_fall(q.player);                  // what was on its way to them lies where they died
    if (!stuff.empty()) r.target = D.add_grave(names_[q.player], stuff, q.point, world_->game_time());
    return Why::None;
}

// It has left their hand: thrown as hard as it can be and no harder.
Why Host::throws(const Request& q, const Body& b, Answer& r) {
    Drops& D = world_->drops();
    if (!D.ready() || !sim_->items) return Why::NotReady;
    if (!sim_->items->valid(q.item)) return Why::Refused;
    const player::ItemDef& d = (*sim_->items)[q.item];
    if (!d.thrown.has) return Why::Refused;
    if (off(q.point, b.at) > kUseReach + kBehind) return Why::OutOfReach;
    const float none[3] = {0, 0, 0};
    if (off(q.vel, none) > 1.2f * d.thrown.speed_max + 5.0f) return Why::Refused;
    if (crowded(1)) return Why::Full;
    const double now = world_->game_time();
    const uint32_t id = d.thrown.point ? D.throw_point(d.id, q.from, q.point, q.vel, now)
                                       : D.throw_held(d.id, q.point, q.rot, q.vel, q.spin, q.count > 0, now);
    if (!id) return Why::Refused;
    D.set_wear(id, q.wear);
    D.set_thrower(id, q.player);
    r.target = id;
    return Why::None;
}

}  // namespace server
}  // namespace engine
