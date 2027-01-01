// WHAT A HIT DOES (docs/adr-036-multiplayer.md phase 3, step 2): the simulation's
// half of a blow -- health, poise, bleeding and burning, a death and what it
// leaves, a wall coming down and what it gives back -- and the fires that are
// built. Who was struck is somebody else's to say: a creature's script, or a
// player's own machine. How it looks goes out through Simulation::Effects.
#include "engine/server/simulation.h"

#include "engine/build/structures.h"
#include "engine/damage.h"
#include "engine/physics/physics_world.h"
#include "engine/world/game_world.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace engine {
namespace server {

// --- blows -----------------------------------------------------------------------

void Simulation::blows(float dt, const std::vector<mobs::Combat::Target>& marks, const mobs::Combat::HitFn& on_player) {
    combat.update(dt, creatures.live(), marks, on_player);
    // Thrown off balance by a parry, now that nothing is walking the swings.
    std::vector<Parry> parried;
    parried.swap(parried_);
    for (const Parry& q : parried)
        if (mobs::Mob* m = creatures.find_live(q.id)) wear(*m, q.poise, q.dx, q.dz);
    tell_settled();
    creature_blows();
}

void Simulation::tell_settled() {
    for (const mobs::Combat::Settled& s : combat.take_settled()) {
        ++tally.met[int(s.how)];
        tally.unanswered += s.late ? 1 : 0;
        mobs::Mob* m = creatures.find_live(s.id);
        if (m && m->serial == s.serial && minds_ok) minds.blow_met(*m, s.player, s.how);
    }
}

bool Simulation::judged(uint32_t id, uint64_t serial, int player, mobs::Combat::Met how, float parry, const float feet[3]) {
    if (!creatures_ok || !combat.judged(id, serial, player, how)) return false;
    if (effects.judged) effects.judged(player, how);
    mobs::Mob* m = creatures.find_live(id);
    if (how == mobs::Combat::Met::Parry && m && m->serial == serial) wear(*m, parry, m->pos[0] - feet[0], m->pos[2] - feet[2]);
    tell_settled();
    return true;
}

// Collected while the swings were walked and applied after: a kill takes the
// victim out of the list. It hears of it at once (on_hurt, with the attacker).
int Simulation::creature_blows() {
    const std::vector<mobs::Combat::CreatureBlow> landed = combat.take_creature_blows();
    int n = 0;
    for (const mobs::Combat::CreatureBlow& b : landed) {
        mobs::Mob* v = creatures.find_live(b.victim);
        if (!v) continue;
        const mobs::CreatureKind& K = table.kinds[size_t(v->kind)];
        if (K.npc) continue;                     // a person: untouched (ADR-022)
        ++n;
        const float through = damage_through(b.types, K.takes);
        const float dealt = b.damage * through * softness(v->pos);
        v->health -= dealt;
        if (b.kind >= 0) afflict(*v, table.kinds[size_t(b.kind)].attack.builds, through, 0);
        if (effects.bitten) effects.bitten(*v, b);
        if (minds_ok) {
            minds.hurt(*v, dealt, b.from, b.attacker);
            v = creatures.find_live(b.victim);   // a hook may have moved the list
            if (!v) continue;
        }
        if (v->health > 0.0f) {
            wear(*v, b.poise, v->pos[0] - b.from[0], v->pos[2] - b.from[2]);
            continue;
        }
        v->health = 0.0f;
        die(b.victim, 0);
        ++tally.by_creatures;
    }
    return n;
}

void Simulation::fight(float dt, const mobs::Combat::HitFn& on_player) {
    blows(dt, targets ? targets() : std::vector<mobs::Combat::Target>(), on_player);
    step_conditions(dt);
    // Drawn by nobody here.
    combat.take_slams();
    combat.take_started();
    combat.take_staggered();
    combat.take_flinched();
}

float Simulation::softness(const float at[3]) const {
    if (!targets || table.tougher <= 0.0f) return 1.0f;
    int near_it = 0;
    for (const mobs::Combat::Target& t : targets())
        near_it += t.present && std::hypot(t.feet[0] - at[0], t.feet[2] - at[2]) <= table.company_m ? 1 : 0;
    return near_it > 1 ? 1.0f / (1.0f + table.tougher * float(near_it - 1)) : 1.0f;
}

bool Simulation::wear(mobs::Mob& m, float poise, float dx, float dz) {
    if (!combat.wear(m, poise, dx, dz)) return false;
    ++tally.staggers;
    if (effects.staggered) effects.staggered(m);
    if (minds_ok) minds.staggered(m);
    return true;
}

Simulation::Struck Simulation::strike(const Strike& s, const std::function<void(const mobs::Mob&, float)>& landed) {
    Struck r;
    if (!creatures_ok || s.damage <= 0.0f) return r;
    mobs::Mob* m = creatures.find_live(s.id);
    if (!m) return r;
    const mobs::CreatureKind& K = table.kinds[size_t(m->kind)];
    // A PERSON takes no blow (ADR-022 decision 8): he steps back from it.
    if (K.npc) { r.npc = true; return r; }
    float damage = s.damage;
    // Asked before the blow, which is the moment it notices.
    if (s.sneak_mult > 1.0f && minds_ok && minds.unaware_s(*m, s.by) >= kSneakUnawareS) {
        damage *= s.sneak_mult;
        r.sneak = true;
        ++tally.sneaks;
    }
    r.through = damage_through(s.types, K.takes);
    damage *= r.through * softness(m->pos);
    // A stab in the back opens as much more as it hurts.
    afflict(*m, s.builds, r.through * (r.sneak ? s.sneak_mult : 1.0f), s.by);
    r.landed = combat.hit(creatures.live(), s.id, damage, r.died);
    if (!r.landed) return r;
    if (landed) landed(*m, r.through);
    // The script first, while it is still live and can be found by id.
    if (minds_ok) minds.hurt(*m, damage, s.from, 0, s.by);
    if (r.died) die(s.id, s.by);
    else if ((m = creatures.find_live(s.id))) wear(*m, s.poise, s.dir[0], s.dir[2]);   // a hook may have moved the list
    return r;
}

// --- bleeding and burning ----------------------------------------------------------

void Simulation::afflict(const mobs::Mob& m, const float builds[kConditions], float k, int by) {
    const mobs::CreatureKind& K = table.kinds[size_t(m.kind)];
    if (K.npc || !items) return;
    for (int c = 0; c < kConditions; ++c) {
        if (builds[c] * k <= 0.0f) continue;
        Afflicted& s = afflicted[m.id];
        if (s.serial != m.serial) { s = Afflicted(); s.serial = m.serial; }
        if (s.a.build(c, builds[c] * k, K.gives_in[c], by, items->conditions) && effects.caught) effects.caught(m, c, by);
    }
}

bool Simulation::in_fire(const float feet[3]) const {
    if (!items) return false;
    const float r = items->conditions.hearth_m;
    for (const std::array<float, 3>& q : hearths_) {
        const float dx = feet[0] - q[0], dz = feet[2] - q[2], dy = feet[1] - q[1];
        if (dx * dx + dz * dz < r * r && dy > -0.3f && dy < 0.9f) return true;
    }
    return false;
}

float Simulation::rain_on(const float feet[3], float h) const {
    const float rain = world_->rain_falling();
    if (rain <= kRainMin) return 0.0f;
    const float head[3] = {feet[0], feet[1] + h + 0.1f, feet[2]}, up[3] = {0.0f, 1.0f, 0.0f};
    float n[3];
    return physics_->static_ray(head, up, 25.0f, n) < 0.0f ? rain : 0.0f;
}

void Simulation::step_conditions(float dt) {
    if (dt <= 0.0f || !items) return;
    const ConditionTuning& T = items->conditions;
    hearths_.clear();
    if (built())
        for (const build::Placed& q : builds_->pieces())
            if ((*builds_->table())[int(q.type)].fuelled() && !q.out) hearths_.push_back({{q.pos[0], q.pos[1], q.pos[2]}});
    if (!creatures_ok) return;
    const float hearth[kConditions] = {0.0f, T.hearth_s * dt};
    const float sea = world_->ground().table().sea_level;
    struct Dying { uint32_t id; int by; };
    std::vector<Dying> dying;
    for (mobs::Mob& m : creatures.live()) {
        const mobs::CreatureKind& K = table.kinds[size_t(m.kind)];
        if (!hearths_.empty() && in_fire(m.pos)) afflict(m, hearth, 1.0f, 0);
        const auto it = afflicted.find(m.id);
        if (it == afflicted.end() || it->second.serial != m.serial) continue;
        Afflictions& a = it->second.a;
        if (!a.any()) {
            if (minds_ok) minds.set_alight(m, false);
            afflicted.erase(it);
            continue;
        }
        float r = 0.4f, h = 1.8f;
        mobs::body_capsule(K.size, r, h);
        if (m.pos[1] < sea - 0.25f) a.left[kBurning] = a.meter[kBurning] = 0.0f;
        const bool bled = a.on(kBleeding), burned = a.on(kBurning);
        if (minds_ok) minds.set_alight(m, burned);
        const float rain = burned ? rain_on(m.pos, h) : 0.0f;
        const float max = mobs::mob_max_health(table, m);
        float hurt = (m.gait == 2 ? T.bleed_run : 1.0f) * a.run(kBleeding, dt, max, 1.0f, T) +
                           K.takes.by[kFire] * a.run(kBurning, dt, max, 1.0f + (T.burn_rain - 1.0f) * rain, T);
        if (hurt <= 0.0f) continue;
        hurt *= softness(m.pos);
        if (effects.sapped) effects.sapped(m);
        m.health = (std::max)(0.0f, m.health - hurt);
        if (m.health <= 0.0f)
            dying.push_back({m.id, bled && a.by[kBleeding] ? a.by[kBleeding] : (burned ? a.by[kBurning] : 0)});
    }
    for (const Dying& d : dying) {
        const mobs::Mob* m = creatures.find_live(d.id);
        if (!m) continue;
        const std::string name = table.kinds[size_t(m->kind)].name;
        ++tally.by_conditions;
        die(d.id, d.by);
        if (effects.succumbed) effects.succumbed(name, d.by);
    }
    // Gone, frozen with its zone or dead: its fire goes with it.
    for (auto it = afflicted.begin(); it != afflicted.end();) {
        const mobs::Mob* m = creatures.find_live(it->first);
        it = m && m->serial == it->second.serial ? std::next(it) : afflicted.erase(it);
    }
}

// --- a death, and what it leaves -----------------------------------------------------

bool Simulation::die(uint32_t id, int killer) {
    const mobs::Mob* m = creatures.find_live(id);
    if (!m) return false;
    if (effects.dying) {
        effects.dying(*m, killer);
        if (!creatures.find_live(id)) return false;      // the story took it away itself
    }
    leave(id);
    return true;
}

void Simulation::leave(uint32_t id) {
    const mobs::Mob* m = creatures.find_live(id);
    if (!m) return;
    const mobs::Mob dead = *m;
    if (effects.body && effects.body(dead)) owed_.push_back({dead, 0.0f, kBodyWaits});
    else if (watched) {
        owed_.push_back({dead, 0.0f, kBurstAfter});
        bursts(dead.serial, kBurstAfter);
    } else throw_loot(dead);
    creatures.kill(id);
    ++tally.killed;
}

void Simulation::pay(uint64_t serial, const float* at) {
    for (size_t i = 0; i < owed_.size(); ++i) {
        if (owed_[i].dead.serial != serial) continue;
        const Owed o = owed_[i];
        owed_.erase(owed_.begin() + std::ptrdiff_t(i));
        throw_loot(o.dead, at);
        return;
    }
}

void Simulation::bursts(uint64_t serial, float in_s) {
    if (bursting_.size() >= 256) bursting_.erase(bursting_.begin());      // nobody is asking
    bursting_.push_back({serial, bodies_stepped + double(in_s)});
}

void Simulation::pay_all() {
    std::vector<Owed> all;
    all.swap(owed_);
    for (const Owed& o : all) throw_loot(o.dead);
}

bool Simulation::owes(uint64_t serial) const {
    for (const Owed& o : owed_) if (o.dead.serial == serial) return true;
    return false;
}

namespace {
uint64_t mix(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}
}  // namespace

// What a kill ROLLS (ADR-017 decision 2): each of the kind's drops rolls its
// chance (plus `star_chance` a star), then a count, times the star level's
// `drops`. The rolls are a hash of the CREATURE, so a test can predict them
// -- and roll them without setting anything down. Entry index, count. `h_out`
// takes the hash where the rolls left it, which the throws go on from.
std::vector<std::pair<size_t, int> > Simulation::roll_loot(const mobs::Mob& m, uint64_t* h_out) const {
    std::vector<std::pair<size_t, int> > rolled;
    if (m.kind < 0 || size_t(m.kind) >= table.kinds.size()) return rolled;
    const mobs::CreatureKind& K = table.kinds[size_t(m.kind)];
    const float mult = table.level(m.stars).drops;
    uint64_t born = 0;
    std::memcpy(&born, &m.born, sizeof born);
    uint64_t h = mix(mix(uint64_t(m.id) * 0x100000001B3ull ^ uint64_t(m.kind)) ^ born);
    for (size_t i = 0; i < K.drops.size(); ++i) {
        const mobs::CreatureKind::Drop& d = K.drops[i];
        h = mix(h ^ (0xD5u + i));
        // The chance rises per star (`star_chance`): a starred goat is likelier to leave its horn.
        const float chance = (std::min)(1.0f, d.chance + d.star_chance * float(m.stars));
        if (float(h >> 40) / float(1ull << 24) >= chance) continue;
        h = mix(h);
        const int span = d.count_max - d.count_min + 1;
        const int base = d.count_min + int(h % uint64_t(span > 0 ? span : 1));
        const int count = int(std::floor(float(base) * mult + 0.5f));
        if (count <= 0) continue;
        rolled.push_back(std::make_pair(i, count));
    }
    if (h_out) *h_out = h;
    return rolled;
}

// THROWN OUT OF THE BODY (ADR-018 decision 1): from its middle -- where it stood,
// or `from`, where its body lies -- each object up and out on a bearing of its
// own, tumbling: up to max_thrown for the whole kill, a count split between them,
// so six mutton out of a two-star sheep are things in the air. Every roll is the
// creature's own, so a death is repeatable. How many items went down.
int Simulation::throw_loot(const mobs::Mob& m, const float* from) {
    if (m.kind < 0 || size_t(m.kind) >= table.kinds.size()) return 0;
    const mobs::CreatureKind& K = table.kinds[size_t(m.kind)];
    Drops& ground = world_->drops();
    const player::DropTuning& T = ground.tuning();
    uint64_t h = 0;
    const std::vector<std::pair<size_t, int> > rolled = roll_loot(m, &h);
    int total = 0;
    for (const std::pair<size_t, int>& r : rolled) total += r.second;
    const int objects = total, cap = T.max_thrown;
    float rad = 0.3f, height = 1.0f;
    mobs::body_capsule(K.size, rad, height);
    const float mid[3] = {from ? from[0] : m.pos[0], from ? from[1] + 0.15f : m.pos[1] + height * 0.55f,
                          from ? from[2] : m.pos[2]};
    int thrown = 0;
    for (size_t e = 0; e < rolled.size(); ++e) {
        const mobs::CreatureKind::Drop& d = K.drops[rolled[e].first];
        int left = rolled[e].second;
        // This entry's share of the objects, at least one.
        int pieces = objects <= cap ? left : (std::max)(1, int(std::floor(float(cap) * float(left) / float(objects))));
        pieces = (std::min)(pieces, left);
        if (!ground.ready()) {
            if (effects.nowhere) effects.nowhere(d.item, left);
            continue;
        }
        for (int p = 0; p < pieces; ++p) {
            const int n = left / (pieces - p);
            left -= n;
            h = mix(h ^ (0x51u + uint64_t(thrown)));
            const float u = float(h & 0xFFFFFFu) / 16777216.0f;
            const float w = float((h >> 24) & 0xFFFFFFu) / 16777216.0f;
            const float v = float((h >> 48) & 0xFFFFu) / 65536.0f;
            // The golden angle spreads them round the body even when the
            // hash bunches; a jitter keeps it from being a pattern.
            const float bearing = 2.39996f * float(thrown) + u * 1.2f + float(m.id % 13u);
            const float out = T.pop_out_ms * (0.6f + 0.6f * w);
            const float up = T.pop_up_ms * (0.75f + 0.5f * v);
            const float vel[3] = {std::sin(bearing) * out, up, std::cos(bearing) * out};
            const float sp = T.pop_spin;
            const float spin[3] = {(u - 0.5f) * 2.0f * sp, (v - 0.5f) * sp, (w - 0.5f) * 2.0f * sp};
            const float at[3] = {mid[0] + std::sin(bearing) * rad * 0.5f, mid[1],
                                 mid[2] + std::cos(bearing) * rad * 0.5f};
            ground.throw_out(d.item, n, at, vel, spin, world_->game_time());
            ++thrown;
        }
    }
    tally.loot += uint64_t(total);
    return total;
}

// --- what is built ---------------------------------------------------------------------

int Simulation::recipe_of(int type) const {
    if (!recipes || !built() || type < 0 || type >= builds_->table()->size()) return -1;
    const std::string& id = (*builds_->table())[type].id;
    for (int i = 0; i < recipes->size(); ++i) if ((*recipes)[i].piece == id) return i;
    return -1;
}

int Simulation::returned(const player::RecipeDef& r, size_t c, float fuel_left) const {
    if (fuel_left < 0.0f || r.piece.empty() || !built()) return r.cost[c].count;
    const build::PieceTable& t = *builds_->table();
    const int p = t.find(r.piece);
    if (p < 0 || !t[p].fuelled() || t[p].fuel_item != r.cost[c].item) return r.cost[c].count;
    return int(std::floor(fuel_left + 1e-4f));
}

float Simulation::fuel_left(uint32_t piece) const {
    const build::Placed* q = built() ? builds_->find(piece) : nullptr;
    if (!q || !(*builds_->table())[int(q->type)].fuelled()) return -1.0f;
    return builds_->fuel_left(piece, world_->game_time());
}

void Simulation::spill(uint32_t piece) {
    const build::Placed* q = built() ? builds_->find(piece) : nullptr;
    if (!q || !world_->drops().ready()) return;
    const float at[3] = {q->pos[0], q->pos[1], q->pos[2]};
    for (const std::string& item : builds_->cook_spill(piece)) world_->drops().add(item, 1, at, world_->game_time());
    // What was in a chest, out of it all round: each slot a thing of its own.
    const std::vector<player::Carried> store = q->store;
    for (size_t i = 0; i < store.size(); ++i) {
        if (store[i].count <= 0) continue;
        const float a = 2.3999632f * float(i), c = std::cos(a), s = std::sin(a);
        const float from[3] = {at[0] + 0.25f * c, at[1] + 0.5f, at[2] + 0.25f * s}, vel[3] = {1.3f * c, 2.2f, 1.3f * s};
        world_->drops().toss(store[i].item, store[i].count, store[i].wear, from, vel, 0, world_->game_time());
    }
    if (!store.empty()) builds_->set_store(piece, {});
}

// Its full cost, whatever took it down (ADR-009 decision 12), onto the ground:
// whoever built it may be two hundred metres away, or not here at all.
void Simulation::refund(int type, const float where[3], float fuel) {
    const int i = recipe_of(type);
    if (i < 0) return;
    const player::RecipeDef& r = (*recipes)[i];
    for (size_t c = 0; c < r.cost.size(); ++c) {
        const int n = returned(r, c, fuel);
        if (n > 0) world_->drops().add(r.cost[c].item, n, where, world_->game_time());
    }
}

bool Simulation::take_blow(uint32_t piece, float damage) {
    const build::Placed* q = built() ? builds_->find(piece) : nullptr;
    if (!q || damage <= 0.0f) return false;
    const float where[3] = {q->pos[0], q->pos[1], q->pos[2]}, fuel = fuel_left(piece);
    const int type = int(q->type);
    if (q->health <= damage && !q->world) spill(piece);   // it is coming down: its meat first
    if (!builds_->damage(piece, damage)) return false;
    refund(type, where, fuel);
    return true;
}

// Only while something is moving, and only what that could reach.
void Simulation::trees_on_builds() {
    felling.clear_build_targets();
    if (!built() || builds_->pieces().empty()) return;
    std::vector<std::array<float, 4> > at;
    felling.moving(at);
    if (at.empty()) return;
    std::vector<TreeFelling::BuildTarget> out;
    for (const build::Placed& q : builds_->pieces()) {
        const build::PieceDef& d = (*builds_->table())[int(q.type)];
        float mid[3], half2 = 0.0f;
        TreeFelling::BuildTarget t;
        t.id = q.id;
        for (int k = 0; k < 3; ++k) {
            mid[k] = 0.5f * (d.lo[k] + d.hi[k]);
            t.h[k] = 0.5f * (d.hi[k] - d.lo[k]);
            half2 += t.h[k] * t.h[k];
        }
        build::piece_point(q.pos, q.rot, mid, t.c);
        const float half = std::sqrt(half2);
        bool near = false;
        for (const std::array<float, 4>& m : at) {
            const float dx = t.c[0] - m[0], dy = t.c[1] - m[1], dz = t.c[2] - m[2], r = m[3] + half;
            near = near || dx * dx + dy * dy + dz * dz <= r * r;
        }
        if (!near) continue;
        const float ex[3] = {1.0f, 0.0f, 0.0f};
        float ax[3];
        build::piece_dir(q.rot, ex, ax);
        t.cs = ax[0];
        t.sn = ax[2];
        out.push_back(t);
    }
    felling.set_build_targets(out.data(), out.size());
}

void Simulation::spend_build_hits() {
    if (felling.build_hits().empty()) return;
    // The list is copied: taking one down changes what it was read from.
    const std::vector<TreeFelling::BuildHit> hits = felling.build_hits();
    felling.clear_build_hits();
    int down = 0;
    for (const TreeFelling::BuildHit& h : hits) down += take_blow(h.id, h.damage) ? 1 : 0;
    if (down && effects.pieces_down) effects.pieces_down(down, true);
}

// --- fires -----------------------------------------------------------------------------

const build::Cover& Simulation::cover_of(const build::Placed& q) {
    return cover_.at(*builds_, q, world_->edits().generation());
}

// Over douse_s of play in full rain. At most one fire's cover is measured a step:
// a wall going up makes every answer stale at once, and a fire can wait a step to
// be rained on.
void Simulation::rain_on_fires(float dt) {
    const build::PieceTable& t = *builds_->table();
    const float rain = world_->rain_falling();
    const uint64_t ground = world_->edits().generation();
    bool measured = false;
    std::vector<uint32_t> gone;
    for (const build::Placed& q : builds_->pieces()) {
        if (!t[int(q.type)].fuelled() || q.out || q.world) continue;
        if (rain <= kRainMin) {
            if (q.soak > 0.0f) builds_->soak_fire(q.id, 0.0f);
            continue;
        }
        if (!cover_.fresh(*builds_, q.id, ground)) {
            if (measured) continue;
            measured = true;
        }
        const bool wet = !cover_of(q).ok();
        if (builds_->soak_fire(q.id, wet ? dt * rain / t.cover().douse_s : 0.0f)) gone.push_back(q.id);
    }
    for (uint32_t id : gone) {
        const build::Placed* q = builds_->find(id);
        if (q && builds_->douse(id, world_->game_time()) && effects.doused) effects.doused(*q);
    }
}

void Simulation::step_fires(float dt) {
    if (!built()) return;
    if (dt > 0.0f) rain_on_fires(dt);
    const double now = world_->game_time();
    builds_->tick_fuel(now);
    // COOKING runs on the game clock too, in seconds of PLAY (a cook rule's
    // cook_s is what a player waits): paused, nothing cooks; run fast, it
    // cooks fast, as a fire burns down fast.
    if (cooked_to_ >= 0.0 && now > cooked_to_ && items && items->day_length_s > 0.0f)
        builds_->tick_cooking(float((now - cooked_to_) * double(items->day_length_s) / 86400.0));
    cooked_to_ = now;
}

}  // namespace server
}  // namespace engine
