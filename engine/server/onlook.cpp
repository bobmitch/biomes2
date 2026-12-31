#include "engine/server/onlook.h"

#include "engine/build/raft.h"
#include "engine/build/structures.h"
#include "engine/mobs/combat.h"
#include "engine/player/swing_volume.h"
#include "engine/rocks/mining.h"
#include "engine/rocks/rock_field.h"
#include "engine/server/picture.h"
#include "engine/world/game_world.h"
#include "engine/world/prop_shapes.h"

#include <algorithm>
#include <cmath>

namespace engine {
namespace server {

namespace {
const float kHead = 1.6f;                  // the hand's height over the feet (main.cpp, kEyeAboveFeet)
const float kSwingHead = 0.15f;            // ... and the head of what is swung (kSwingHeadR)
const double kPutDown = 1.2;               // seconds a change waits for somebody to have done it,
const double kSwung = 1.5;                 // ... and a blow for word of what it did
const float kLanding = 0.4f;               // metres: less is a step down
const double kLate = 0.25;                 // seen this long after it began or landed, it was before their time

float len(const float v[3]) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
float off(const float a[3], const float b[3]) { const float d[3] = {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; return len(d); }
void  copy(const float* a, float* b) { for (int k = 0; k < 3; ++k) b[k] = a[k]; }
void  ways(float yaw, float pitch, float fwd[3], float up[3]) {
    const float cp = std::cos(pitch), sp = std::sin(pitch), sy = std::sin(yaw), cy = std::cos(yaw);
    fwd[0] = cp * sy; fwd[1] = sp; fwd[2] = cp * cy;
    up[0] = -sp * sy; up[1] = cp; up[2] = -sp * cy;
}
// The point of a segment nearest to `p`.
void nearest(const float a[3], const float b[3], const float p[3], float out[3]) {
    float ab[3], l2 = 0.0f, u = 0.0f;
    for (int k = 0; k < 3; ++k) { ab[k] = b[k] - a[k]; l2 += ab[k] * ab[k]; u += (p[k] - a[k]) * ab[k]; }
    u = l2 > 1e-8f ? (std::max)(0.0f, (std::min)(1.0f, u / l2)) : 0.0f;
    for (int k = 0; k < 3; ++k) out[k] = a[k] + ab[k] * u;
}
}  // namespace

// --- what an act throws up and sounds like -----------------------------------------------

int Shows::throws(const char* row, const float pos[3], const float dir[3], float radius, float size, int count) {
    ++tally[row];
    return burst ? burst(row, pos, dir, radius, size, count) : 0;
}
void Shows::says(const char* id, const float pos[3], float gain) {
    ++tally[id];
    if (sound) sound(id, pos, gain);
}

void Shows::swung(const float eye[3], const float fwd[3], bool fist) {
    const float at[3] = {eye[0] + fwd[0], eye[1] + fwd[1], eye[2] + fwd[2]};
    says(fist ? "punch" : "axe_swing", at);
}
void Shows::knock(const float at[3], bool hard, float gain) { says(hard ? "chop_hard" : "chop_wood", at, gain); }
void Shows::bite(const float at[3], const float fwd[3], const float up[3], bool standing, int times) {
    // Back towards whoever swung and upwards, as they fly off a real one.
    const float dir[3] = {-fwd[0] + up[0] * 0.8f, -fwd[1] + up[1] * 0.8f, -fwd[2] + up[2] * 0.8f};
    for (; times > 0; --times) throws("wood_chip", at, dir);
    // A standing tree shakes leaves down with it. Not a felled log, which has no crown left.
    if (!standing) return;
    const float crown[3] = {at[0], at[1] + 5.0f, at[2]}, down[3] = {0.0f, -1.0f, 0.0f};
    throws("leaf", crown, down);
}
void Shows::tree_falls(const float at[3]) { says("tree_fall", at); }
void Shows::ore_hit(const float at[3], const float fwd[3], bool pick) {
    const float back[3] = {-fwd[0] * 0.8f, -fwd[1] * 0.8f + 0.9f, -fwd[2] * 0.8f};
    throws("grit", at, back);
    says("mine_hit", at, pick ? 1.0f : 0.6f);
}
void Shows::ore_breaks(const float at[3], const float fwd[3], int chunks) {
    if (chunks <= 0) return;
    const float up[3] = {0.0f, 1.0f, 0.0f}, pos[3] = {at[0] - fwd[0] * 0.35f, at[1] + 0.25f, at[2] - fwd[2] * 0.35f};
    for (int c = 0; c < chunks; ++c) throws("grit", pos, up);
    says("mine_break", at);
}
void Shows::piece_hit(const float at[3], const float fwd[3]) {
    const float back[3] = {-fwd[0] * 0.7f, -fwd[1] * 0.7f + 0.9f, -fwd[2] * 0.7f};
    throws("wood_chip", at, back);
    says("hit_piece", at);
}
int Shows::sapling(const float crown[3]) {
    const float down[3] = {0.0f, -1.0f, 0.0f};
    return throws("leaf", crown, down);
}
void Shows::blood(const float at[3], const float dir[3]) {
    const float back[3] = {-dir[0] * 0.7f, -dir[1] * 0.7f + 0.9f, -dir[2] * 0.7f};
    throws("blood", at, back);
}
void Shows::flesh(const float at[3], float gain) { says("hit_creature", at, gain); }
void Shows::crit(const float at[3], const float dir[3]) {
    const float back[3] = {-dir[0] * 0.9f, -dir[1] * 0.9f + 1.2f, -dir[2] * 0.9f};
    throws("blood", at, back);
}
void Shows::dug(const float hit[3], const float fwd[3]) {
    says("dig", hit);
    const float back[3] = {-fwd[0] * 0.9f, 1.1f, -fwd[2] * 0.9f};
    throws("dirt", hit, back);
    if (debris) debris(hit, fwd, false);
}
void Shows::dig_refused(const float hit[3], const float fwd[3]) {
    ore_hit(hit, fwd, false);
    if (debris) debris(hit, fwd, true);
}
void Shows::placed(const float at[3]) { says("build_place", at); }
void Shows::taken_down(const float at[3]) { says("build_remove", at); }
void Shows::splinters(const float at[3]) {
    const float up[3] = {0.0f, 1.0f, 0.0f};
    throws("wood_chip", at, up);
    says("hit_piece", at);
}
void Shows::guarded(const float feet[3], float yaw, bool parry) {
    const float at[3] = {feet[0] + 0.5f * std::sin(yaw), feet[1] + 1.3f, feet[2] + 0.5f * std::cos(yaw)};
    const float out[3] = {std::sin(yaw), 0.6f, std::cos(yaw)};
    throws(parry ? "spark" : "wood_chip", at, out);
    says(parry ? "parry" : "block", at);
}
void Shows::bitten(const float at[3]) { const float up[3] = {0.0f, 1.2f, 0.0f}; throws("blood", at, up); }
void Shows::creature_staggers(const float feet[3]) { const float at[3] = {feet[0], feet[1] + 1.0f, feet[2]}; says("creature_stagger", at); }
void Shows::threw(const float from[3]) { says("throw", from); }
void Shows::drew(const float feet[3]) { says("bow_draw", feet); }
void Shows::loosed(const float from[3]) { says("bow_loose", from); }
void Shows::lands(const float at[3], const float back[3], float speed, bool stuck) {
    says("throw_land", at, stuck ? 1.0f : (std::min)(1.0f, 0.2f + speed * 0.1f));
    if (stuck) throws("grit", at, back);
}
void Shows::hurt(const float feet[3]) { says("player_hurt", feet); }
void Shows::staggered(const float feet[3]) { says("player_stagger", feet); }
void Shows::leapt(const float feet[3]) { says("jump", feet); }
void Shows::landed(const float feet[3], float fell) { says("land", feet, (std::min)(1.5f, 0.6f + 0.15f * fell)); }
void Shows::step(const float feet[3], const float back[3], float gait_db, bool wood) {
    says(wood ? "footstep_wood" : "footstep", feet, (std::min)(1.6f, std::pow(10.0f, (gait_db - 60.0f) / 40.0f)));
    const float at[3] = {feet[0], feet[1] + 0.04f, feet[2]};
    throws("grit", at, back);
}
void Shows::stroke(const float at[3], float hard) {
    const float up[3] = {0.0f, 1.0f, 0.0f};
    throws("splash", at, up, 0.35f, 0.6f, 4 + int(6.0f * hard));
    throws("spray", at, up, 0.4f, 0.8f, 6 + int(10.0f * hard));
}

// --- the onlooker --------------------------------------------------------------------------

void Onlook::init(const Stores& s, const PropShapes& shapes, bool knows) {
    s_ = s;
    shapes_ = &shapes;
    knows_ = knows;
}

void Onlook::clear() {
    seen_.clear();
    blows_.clear();
    changes_.clear();
    beasts_.clear();
    flights_.clear();
    mine_.clear();
    placing_.clear();
}

const player::ToolStats& Onlook::tool_of(int item) const { return s_.items->valid(item) ? (*s_.items)[item].tool : s_.items->tuning.fist; }
player::ToolUse Onlook::use_of(int item) const { return s_.items->valid(item) ? (*s_.items)[item].use : player::ToolUse::None; }

// --- what changes ----------------------------------------------------------------------------

// One as it stands here now, to be found by a blow also when it is gone.
bool Onlook::capture(Of of, uint64_t k, Target& t) const {
    t.of = of;
    t.key = k;
    switch (of) {
    case Of::Wood: {
        float at[3] = {0, 0, 0};
        bool there = false;
        for (const worldgen::TreeInstance& q : s_.world->tree_field().standing())
            if (q.id == k) { at[0] = q.x; at[1] = q.y; at[2] = q.z; there = true; break; }
        if (!there) return false;
        std::vector<TreeFelling::WoodShape> all;
        s_.felling->wood_near(at, 0.2f, all);
        for (const TreeFelling::WoodShape& w : all) if (!w.piece && w.key == k) { t.wood = w; copy(w.a, t.at); return true; }
        return false;
    }
    case Of::Log: {
        TreeFelling::LogState l;
        if (!s_.felling->log_state(k, l)) return false;
        std::vector<TreeFelling::WoodShape> all;
        s_.felling->wood_near(l.pos, 40.0f, all);
        for (const TreeFelling::WoodShape& w : all)
            if (w.piece && w.key == k) {
                t.wood = w;
                t.tree = l.tree;
                for (int i = 0; i < 3; ++i) t.at[i] = 0.5f * (w.a[i] + w.b[i]);
                return true;
            }
        return false;
    }
    case Of::Ore:
        for (const worldgen::RockInstance& r : s_.world->rock_field().rocks()) {
            if (r.id != k) continue;
            t.rock = r.kind;
            t.at[0] = r.x; t.at[1] = r.y + 0.3f * r.size; t.at[2] = r.z;
            t.r = 0.45f * r.size;
            return true;
        }
        return false;
    case Of::Sapling: {
        Forage& F = s_.world->forage();
        for (const worldgen::ForageInstance& f : F.plants()) {
            if (f.id != k) continue;
            const float at[3] = {f.x, f.y, f.z};
            std::vector<Forage::StrikeShape> all;
            F.strike_shapes(at, 0.2f, s_.world->game_time(), all);
            for (const Forage::StrikeShape& p : all) if (p.id == k) { t.plant = p; copy(p.foot, t.at); return true; }
        }
        return false;
    }
    case Of::Piece: {
        const build::Placed* q = s_.builds && s_.builds->table() ? s_.builds->find(uint32_t(k)) : nullptr;
        if (!q) return false;
        std::vector<build::Structures::AimBox> all;
        s_.builds->boxes_in_reach(q->pos, 1.0f, all);
        for (build::Structures::AimBox& b : all) {
            if (b.id != q->id) continue;
            copy(b.lo, t.box[0]);
            copy(b.hi, t.box[1]);
            t.tris.swap(b.tris);
            for (int i = 0; i < 3; ++i) t.at[i] = 0.5f * (t.box[0][i] + t.box[1][i]);
            return true;
        }
        return false;
    }
    case Of::Creature: case Of::Ground: break;
    }
    return false;
}

void Onlook::told(const Event& e) {
    if (!shapes_ || !s_.items || (e.tell != Tell::Thing && e.tell != Tell::Gone && e.tell != Tell::Dig)) return;
    if (changes_.size() > 256) return;
    Change c;
    c.born = now_;
    const bool gone = e.tell == Tell::Gone;
    if (e.tell == Tell::Dig) {
        // A pick's, and not what the story digs.
        if (e.dig.fill || e.dig.radius > 1.0f) return;
        c.what.of = Of::Ground;
        copy(e.dig.at, c.what.at);
        changes_.push_back(c);
        return;
    }
    switch (e.what) {
    case What::Tree: {
        if (gone) return;
        TreeFelling::TreeState was;
        const float had = s_.felling->tree_state(uint32_t(e.key), was) ? was.damage : 0.0f;
        if (s_.world->tree_field().is_felled(uint32_t(e.key)) || !(e.tree.felled || e.tree.damage > had + 1.0e-3f)) return;
        if (!capture(Of::Wood, e.key, c.what)) return;
        c.gone = c.felled = e.tree.felled;
        break;
    }
    case What::Log: {
        TreeFelling::LogState was;
        if (!s_.felling->log_state(e.key, was) || (!gone && e.log.health >= was.health - 1.0e-3f && e.log.stage == was.stage)) return;
        if (!capture(Of::Log, e.key, c.what)) return;
        c.gone = gone;
        break;
    }
    case What::Ore: {
        if (gone || !capture(Of::Ore, e.key, c.what)) return;
        const float had = s_.mining->taken(e.key);
        if (e.ore.taken <= had + 1.0e-3f || size_t(c.what.rock) >= shapes_->rock_looks.size()) return;
        const RockKindLook& k = shapes_->rock_looks[size_t(c.what.rock)];
        const float size0 = c.what.r / 0.45f / RockField::mined_scale(s_.mining->left(e.key));
        const float health = Mining::node_health(k, size0);
        const int   n = Mining::node_chunks(k, size0);
        auto broken = [&](float taken) { return taken >= health ? n : (std::min)(n, int(std::floor(taken / (health / float(n)) + 1e-4f))); };
        c.broke = n > 0 ? broken(e.ore.taken) - broken(had) : 0;
        c.gone = e.ore.left <= 0.0f;
        break;
    }
    case What::Plant: {
        if (gone || !capture(Of::Sapling, e.key, c.what)) return;           // any other kind is only picked
        Forage::Done was;
        s_.world->forage().done(uint32_t(e.key), was);
        if (!(e.plant.picked && !was.picked) && e.plant.blows <= was.blows) return;
        c.gone = e.plant.picked;
        break;
    }
    case What::Piece: {
        if (!s_.builds || !s_.builds->table()) return;
        const build::Placed* q = s_.builds->find(uint32_t(e.key));
        if (!q) {
            // Somebody has put it there, unless the world has, or it was this machine's own player.
            const double rate = 86400.0 / double((std::max)(1.0f, s_.items->day_length_s));       // game seconds in one of play
            if (gone || e.piece.world || s_.world->game_time() - e.piece.placed_s > 5.0 * rate) return;
            for (size_t i = 0; i < placing_.size(); ++i) {
                const Request& m = placing_[i].second;
                if (m.ask != Ask::Place || m.type != e.piece.type || off(m.point, e.piece.pos) > 0.1f) continue;
                placing_.erase(placing_.begin() + std::ptrdiff_t(i));
                return;
            }
            if (off(ear_, e.piece.pos) < kNear) shows.placed(e.piece.pos);
            return;
        }
        if (!gone && e.piece.health >= q->health - 1.0e-3f) return;
        if (!capture(Of::Piece, e.key, c.what)) return;
        c.gone = gone;
        if (!gone) break;
        for (size_t i = 0; i < placing_.size(); ++i)
            if (placing_[i].second.ask == Ask::TakeDown && placing_[i].second.target == e.key) { placing_.erase(placing_.begin() + std::ptrdiff_t(i)); return; }
        for (const auto& p : seen_)
            if (p.second.here && use_of(p.second.hand) == player::ToolUse::Hammer && off(p.second.at, q->pos) < 10.0f) {
                if (off(ear_, q->pos) < kNear) shows.taken_down(q->pos);
                return;
            }
        break;
    }
    case What::Vessel: {
        const build::Raft* r = s_.vessels ? s_.vessels->find(uint32_t(e.key)) : nullptr;
        const float sea = s_.world->ground().params().sea_level;
        if (!r) {
            if (gone) return;
            const float at[3] = {e.vessel.at[0], sea, e.vessel.at[1]};
            for (size_t i = 0; i < placing_.size(); ++i) {
                const Request& m = placing_[i].second;
                if (m.ask != Ask::Place || m.type != e.vessel.type || std::hypot(m.point[0] - at[0], m.point[2] - at[2]) > 3.0f) continue;
                placing_.erase(placing_.begin() + std::ptrdiff_t(i));
                return;
            }
            if (off(ear_, at) < kNear) shows.placed(at);
            return;
        }
        const float at[3] = {r->pos[0], r->pos[1], r->pos[2]};
        if (off(ear_, at) > kNear || r->sinking) return;
        if (gone) {
            for (size_t i = 0; i < placing_.size(); ++i)
                if (placing_[i].second.ask == Ask::Haul && placing_[i].second.target == e.key) { placing_.erase(placing_.begin() + std::ptrdiff_t(i)); return; }
            shows.taken_down(at);
        } else if (e.vessel.health < r->health - 1.0e-3f && r->helm != me) shows.splinters(at);     // its own steersman has seen it strike
        return;
    }
    default: return;
    }
    changes_.push_back(c);
}

namespace {
bool strikes(Ask a, int& of) {
    switch (a) {
    case Ask::StrikeWood: of = 0; return true;
    case Ask::StrikeOre: of = 2; return true;
    case Ask::StrikeSapling: of = 3; return true;
    case Ask::StrikePiece: of = 4; return true;
    case Ask::StrikeCreature: of = 5; return true;
    default: return false;
    }
}
}  // namespace

void Onlook::mine(const Request& q) {
    if (q.ask == Ask::Place || q.ask == Ask::TakeDown || q.ask == Ask::Haul) {
        placing_.push_back(std::make_pair(now_, q));
        if (placing_.size() > 64) placing_.erase(placing_.begin());
    }
    int of = 0;
    if (!strikes(q.ask, of)) return;
    if (q.ask == Ask::StrikeWood && q.piece) of = int(Of::Log);
    Own& o = mine_[Key(of, q.ask == Ask::StrikeCreature ? q.serial : q.target)];
    ++o.open;
    o.when = now_;
}
void Onlook::mine(const Request& q, const Answer& a) {
    int of = 0;
    if (!strikes(q.ask, of)) return;
    if (q.ask == Ask::StrikeWood && q.piece) of = int(Of::Log);
    const auto o = mine_.find(Key(of, q.ask == Ask::StrikeCreature ? q.serial : q.target));
    if (o == mine_.end()) return;
    o->second.open = (std::max)(0, o->second.open - 1);
    if (a.ok && (a.gone || a.broken > 0 || (q.ask == Ask::StrikeWood && a.result >= TreeFelling::kChopFelled))) o->second.took = now_;
}

void Onlook::asked(const Request& q) {
    has_going_ = false;
    if (q.player == me) return;
    if (q.ask == Ask::TakeDown && s_.builds && s_.builds->table())
        if (const build::Placed* p = s_.builds->find(uint32_t(q.target))) { copy(p->pos, going_); has_going_ = true; }
    if (q.ask == Ask::Haul && s_.vessels)
        if (const build::Raft* r = s_.vessels->find(uint32_t(q.target))) { copy(r->pos, going_); has_going_ = true; }
}

void Onlook::did(const Request& q, const Answer& a) {
    if (!knows_ || !a.ok || q.player == me || changes_.size() > 256) return;
    Change c;
    c.born = now_;
    c.by = q.player;
    c.what.key = q.target;
    copy(q.point, c.what.point);
    copy(q.dir, c.dir);
    switch (q.ask) {
    case Ask::StrikeCreature:
        // What was thrown is the host's own to see hit (keep.h, Thrown).
        if (a.npc || q.thrown) return;
        c.what.of = Of::Creature;
        break;
    case Ask::StrikeWood:
        c.what.of = q.piece ? Of::Log : Of::Wood;
        c.hard = a.result == TreeFelling::kChopTooHard;
        c.felled = a.result == TreeFelling::kChopFelled;
        break;
    case Ask::StrikeSapling: {
        c.what.of = Of::Sapling;
        const Forage& F = s_.world->forage();
        for (const worldgen::ForageInstance& f : F.plants()) if (f.id == q.target) { c.what.plant.foot[0] = f.x; c.what.plant.foot[1] = f.y; c.what.plant.foot[2] = f.z; c.what.plant.height = 0.6f * F.scale_of(f); }
        break;
    }
    case Ask::StrikeOre: c.what.of = Of::Ore; c.broke = a.broken; break;
    case Ask::StrikePiece: c.what.of = Of::Piece; break;
    case Ask::Dig:
        if (q.fill || q.radius > 1.0f) return;
        c.what.of = Of::Ground;
        if (off(q.hit, q.point) < 2.5f) copy(q.hit, c.what.point);
        break;
    case Ask::Place: if (off(ear_, q.point) < kNear) shows.placed(q.point); return;
    case Ask::TakeDown: case Ask::Haul: if (has_going_ && off(ear_, going_) < kNear) shows.taken_down(going_); return;
    default: return;
    }
    changes_.push_back(c);
}

// --- a blow ------------------------------------------------------------------------------------

Onlook::Blow Onlook::blow_of(const Person& p) const {
    Blow b;
    b.who = p.id;
    b.item = p.with;
    b.at = now_;
    b.eye[0] = p.at[0]; b.eye[1] = p.at[1] + kHead; b.eye[2] = p.at[2];
    ways(p.yaw, p.pitch, b.fwd, b.up);
    return b;
}

// Everything the swing reaches, nearest the middle of it first, as the one who made it has it
// (main.cpp, swing_query): through what stands here, and what has only just stopped.
void Onlook::reach(const Blow& b, std::vector<Target>& out) const {
    out.clear();
    const player::ToolStats& tool = tool_of(b.item);
    const float gather = tool.reach_m + 1.0f;
    std::vector<Target> all;
    std::set<Key> gone;
    std::set<uint32_t> trees;
    for (const Change& c : changes_) {
        if (!c.gone || knows_ || now_ - c.born > 0.6 || c.what.of == Of::Creature) continue;       // `beasts_` has those
        gone.insert(key(c.what));
        if (c.what.of == Of::Wood) trees.insert(uint32_t(c.what.key));
        if (c.what.of == Of::Log) trees.insert(c.what.tree);
        all.push_back(c.what);
    }
    if (s_.creatures && s_.creatures->table()) {
        const std::vector<mobs::Mob>& live = s_.creatures->live();
        auto add = [&](const mobs::Mob& m) {
            if (off(m.pos, b.eye) > gather + 2.5f) return;
            Target t;
            t.of = Of::Creature;
            t.key = m.serial;
            t.mob = m;
            all.push_back(t);
        };
        if (knows_) for (const mobs::Mob& m : live) add(m);
        else for (const auto& q : beasts_) if (q.second.here || now_ - q.second.gone < 0.4) add(q.second.mob);
    }
    if (s_.world->forage_on() && s_.world->forage().ready()) {
        std::vector<Forage::StrikeShape> ss;
        s_.world->forage().strike_shapes(b.eye, gather, s_.world->game_time(), ss);
        for (const Forage::StrikeShape& f : ss) { Target t; t.of = Of::Sapling; t.key = f.id; t.plant = f; if (!gone.count(key(t))) all.push_back(t); }
    }
    {
        std::vector<TreeFelling::WoodShape> ws;
        s_.felling->wood_near(b.eye, gather, ws);
        for (const TreeFelling::WoodShape& w : ws) {
            Target t;
            t.of = w.piece ? Of::Log : Of::Wood;
            t.key = w.key;
            t.wood = w;
            TreeFelling::LogState l;
            if (w.piece && s_.felling->log_state(w.key, l)) t.tree = l.tree;
            // What has just come of one that is still to be struck is not there yet.
            if (!gone.count(key(t)) && !(w.piece && trees.count(t.tree))) all.push_back(t);
        }
    }
    for (const worldgen::RockInstance& r : s_.world->rock_field().rocks()) {
        if (std::hypot(r.x - b.eye[0], r.z - b.eye[2]) > gather + r.size) continue;
        Target t;
        t.of = Of::Ore;
        t.key = r.id;
        t.rock = r.kind;
        t.at[0] = r.x; t.at[1] = r.y + 0.3f * r.size; t.at[2] = r.z;
        t.r = 0.45f * r.size;
        if (!gone.count(key(t))) all.push_back(t);
    }
    if (s_.builds && s_.builds->table()) {
        std::vector<build::Structures::AimBox> bs;
        s_.builds->boxes_in_reach(b.eye, gather, bs);
        for (build::Structures::AimBox& q : bs) {
            Target t;
            t.of = Of::Piece;
            t.key = q.id;
            copy(q.lo, t.box[0]);
            copy(q.hi, t.box[1]);
            t.tris.swap(q.tris);
            if (!gone.count(key(t))) all.push_back(std::move(t));
        }
    }
    std::vector<player::SwingShape> shapes;
    auto capsule = [&](size_t of, const float p[3], const float q[3], float r, bool solid) {
        player::SwingShape s;
        copy(p, s.a);
        copy(q, s.b);
        s.r = r;
        s.solid = solid;
        s.owner = uint32_t(of);
        shapes.push_back(s);
    };
    for (size_t i = 0; i < all.size(); ++i) {
        const Target& t = all[i];
        switch (t.of) {
        case Of::Creature: {
            const mobs::CreatureTable& T = *s_.creatures->table();
            if (t.mob.kind < 0 || size_t(t.mob.kind) >= T.kinds.size()) break;
            const mobs::CreatureKind& K = T.kinds[size_t(t.mob.kind)];
            QuadHitCapsule c[3];
            const int n = mobs::creature_hit_shapes(K, t.mob, K.scale * T.level(t.mob.stars).scale, nullptr, c);
            for (int k = 0; k < n; ++k) capsule(i, c[k].a, c[k].b, c[k].r, false);
            break;
        }
        case Of::Sapling: {
            const Forage::StrikeShape& f = t.plant;
            const float top[3] = {f.foot[0], f.foot[1] + f.height, f.foot[2]}, mid[3] = {f.foot[0], f.foot[1] + 0.45f * f.height, f.foot[2]};
            capsule(i, f.foot, top, f.stem_r, false);
            capsule(i, mid, top, f.crown_r, false);
            break;
        }
        case Of::Wood: case Of::Log: capsule(i, t.wood.a, t.wood.b, t.wood.r, true); break;
        case Of::Ore: capsule(i, t.at, t.at, t.r, true); break;
        case Of::Piece: {
            player::SwingShape s;
            s.box = true;
            copy(t.box[0], s.lo);
            copy(t.box[1], s.hi);
            if (!t.tris.empty()) { s.tris = t.tris.data(); s.ntris = t.tris.size() / 9; }
            s.owner = uint32_t(i);
            shapes.push_back(s);
            break;
        }
        case Of::Ground: break;
        }
    }
    if (shapes.empty()) return;
    player::SwingVolume v;
    copy(b.eye, v.origin);
    copy(b.fwd, v.dir);
    v.reach = tool.reach_m;
    v.arc_deg = tool.arc_deg;
    v.arc_v_deg = tool.arc_v_deg;
    v.head_r = kSwingHead;
    const GameWorld* w = s_.world;
    const std::vector<player::SwingHit> hits = player::sweep(v, shapes, [w](const float from[3], const float to[3]) {
        float d[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
        const float l = len(d);
        if (l < 0.05f) return true;
        for (float& x : d) x /= l;
        float hit[3], dist = 0.0f;
        return !w->aim_terrain(from, d, l - 0.02f, hit, dist);
    });
    for (const player::SwingHit& h : hits) {
        Target t = all[h.owner];
        copy(h.point, t.point);
        t.first = h.centre_first;
        out.push_back(std::move(t));
    }
}

// WHAT IT THROWS UP, as the one who swung it has it (main.cpp, land_swing_now). On a host only
// what is never asked for: the rest is known, and comes by `did`.
void Onlook::lands(Blow& b) {
    const player::ToolStats& tool = tool_of(b.item);
    const player::ToolUse use = use_of(b.item);
    const bool fist = !s_.items->valid(b.item), pick = use == player::ToolUse::Pick;
    const bool weapon = use == player::ToolUse::Weapon || use == player::ToolUse::Torch;
    shows.swung(b.eye, b.fwd, fist);
    std::vector<Target> all;
    reach(b, all);
    bool piece = false, ore = false, wood = false, other = false, jarred = false, blocked = false;
    auto hit = [&](const Target& t) { b.hits.insert(key(t)); };
    for (const Target& t : all) blocked = blocked || t.first;
    if (!fist)
        for (const Target& t : all) {
            if (t.of != Of::Piece || !t.first || tool.damage <= 0.0f) continue;
            piece = true;
            hit(t);
            if (!knows_) shows.piece_hit(t.point, b.fwd);
        }
    for (const Target& t : all) {
        if (t.of != Of::Ore || (!pick && !t.first)) continue;
        const RockKindLook* k = t.rock >= 0 && size_t(t.rock) < shapes_->rock_looks.size() ? &shapes_->rock_looks[size_t(t.rock)] : nullptr;
        if (!k || k->item.empty()) continue;
        ore = true;
        hit(t);
        if (!knows_ || !pick || tool.tier < k->tool_tier) shows.ore_hit(t.point, b.fwd, pick);
    }
    for (const Target& t : all) {
        if (t.of != Of::Wood && t.of != Of::Log) continue;
        if (weapon && t.first) { shows.knock(t.point, true); jarred = true; }
        if (fist || weapon || pick) continue;
        wood = true;
        hit(t);
        if (knows_) continue;
        const bool hard = s_.felling->too_hard(t.wood, tool.tier) > 0;
        if (!b.knocked) shows.knock(t.point, hard);
        b.knocked = true;
        if (!hard) shows.bite(t.point, b.fwd, b.up, t.of == Of::Wood);
    }
    for (const Target& t : all) {
        if (t.of != Of::Sapling) continue;
        other = true;
        hit(t);
        if (knows_) continue;
        const float crown[3] = {t.plant.foot[0], t.plant.foot[1] + 0.75f * t.plant.height, t.plant.foot[2]};
        shows.sapling(crown);
        s_.world->forage().knock(uint32_t(t.key), b.fwd[0], b.fwd[2]);
    }
    if (bushes) bushes(b.eye, b.fwd, tool);
    for (const Target& t : all) {
        if (t.of != Of::Creature || tool.flesh() <= 0.0f || s_.creatures->table()->kinds[size_t(t.mob.kind)].npc) continue;
        other = true;
        hit(t);
        if (knows_) continue;
        shows.blood(t.point, b.fwd);
        shows.flesh(t.point);
        if (struck) struck(t.mob.id, t.point, b.fwd);
    }
    if (pick && tool.dig_depth_m > 0.0f && !other && !piece && !ore && !blocked) ground_hit(b);
    if (!fist && !pick && !other && !piece && !ore && !wood && !jarred)
        for (const Target& t : all)
            if (t.of == Of::Ore && t.first) { shows.ore_hit(t.point, b.fwd, false); break; }
    blows_.push_back(b);
}

// A pick that met nothing else: the ground under it, if it may be dug that deep.
void Onlook::ground_hit(Blow& b) {
    const player::ToolStats& tool = tool_of(b.item);
    // The hole is here already, in most cases: what was dug is told of sooner than it is seen.
    for (Change& c : changes_) {
        if (c.what.of != Of::Ground || (knows_ ? c.by != b.who : off(c.what.at, b.eye) > tool.reach_m + 1.5f)) continue;
        if (knows_) return;
        float d[3], hit[3];
        for (int k = 0; k < 3; ++k) d[k] = b.eye[k] - c.what.at[k];
        const float l = (std::max)(0.1f, len(d));
        for (int k = 0; k < 3; ++k) hit[k] = c.what.at[k] + 0.3f * d[k] / l;
        shows.dug(hit, b.fwd);
        c.born = -1.0e9;                                    // that was it
        b.dug = true;
        return;
    }
    const GameWorld::AimedDig a = s_.world->dig_target(b.eye, b.fwd, tool.reach_m + 0.25f);
    if (!a.hit) return;
    const float depth = s_.world->original_depth(a.centre, tool.dig_depth_m - tool.dig_radius_m);
    const bool deep = depth + tool.dig_radius_m > tool.dig_depth_m + 1e-3f;
    if (deep) shows.dig_refused(a.hit_pos, b.fwd);
    else if (!knows_) { shows.dug(a.hit_pos, b.fwd); b.dug = true; }
}

// --- putting the one down to the other ------------------------------------------------------

void Onlook::raise(Blow* b, const Change& c, const float at[3], const float fwd[3], const float up[3]) {
    switch (c.what.of) {
    case Of::Wood: case Of::Log:
        if (!b || !b->knocked) shows.knock(at, c.hard);
        if (b) b->knocked = true;
        if (!c.hard) shows.bite(at, fwd, up, c.what.of == Of::Wood);
        break;
    case Of::Ore: shows.ore_hit(at, fwd, true); break;
    case Of::Sapling: {
        const float crown[3] = {c.what.plant.foot[0], c.what.plant.foot[1] + 0.75f * c.what.plant.height, c.what.plant.foot[2]};
        shows.sapling(crown);
        if (!knows_) s_.world->forage().knock(uint32_t(c.what.key), fwd[0], fwd[2]);
        break;
    }
    case Of::Piece: shows.piece_hit(at, fwd); break;
    case Of::Creature:
        shows.blood(at, fwd);
        shows.flesh(at);
        if (struck && !knows_) struck(c.what.mob.id, at, fwd);
        break;
    case Of::Ground: shows.dug(at, fwd); break;
    }
}

void Onlook::result(const Change& c, const float at[3], const float fwd[3]) {
    if (c.felled) shows.tree_falls(at);
    shows.ore_breaks(at, fwd, c.broke);
}

// Could that blow have done it, by where they stood? What is seen of two things is never quite
// of one moment, so with room to spare. `at`: where it would have met.
bool Onlook::about(const Blow& b, const Change& c, float at[3]) const {
    const player::ToolStats& tool = tool_of(b.item);
    const player::ToolUse use = use_of(b.item);
    const bool fist = !s_.items->valid(b.item);
    float aim[3];
    for (int k = 0; k < 3; ++k) aim[k] = b.eye[k] + 1.5f * b.fwd[k];
    float r = 0.0f;
    switch (c.what.of) {
    case Of::Wood: case Of::Log: if (use != player::ToolUse::Axe) return false; nearest(c.what.wood.a, c.what.wood.b, aim, at); r = c.what.wood.r; break;
    case Of::Ore: if (use != player::ToolUse::Pick) return false; copy(c.what.at, at); r = c.what.r; break;
    case Of::Sapling: { const float top[3] = {c.what.plant.foot[0], c.what.plant.foot[1] + c.what.plant.height, c.what.plant.foot[2]}; nearest(c.what.plant.foot, top, aim, at); break; }
    case Of::Piece: if (fist) return false; for (int k = 0; k < 3; ++k) at[k] = (std::max)(c.what.box[0][k], (std::min)(c.what.box[1][k], aim[k])); break;
    case Of::Creature: {
        const float top[3] = {c.what.mob.pos[0], c.what.mob.pos[1] + 1.4f, c.what.mob.pos[2]};
        nearest(c.what.mob.pos, top, aim, at);
        r = 0.4f;
        break;
    }
    case Of::Ground: if (use != player::ToolUse::Pick || b.dug) return false; copy(c.what.at, at); break;
    }
    float d[3];
    for (int k = 0; k < 3; ++k) d[k] = at[k] - b.eye[k];
    const float l = len(d), slack = c.what.of == Of::Creature ? 1.5f : 0.6f;
    if (l > tool.reach_m + r + slack) return false;
    if (l > 0.6f && (d[0] * b.fwd[0] + d[1] * b.fwd[1] + d[2] * b.fwd[2]) / l < 0.4f) return false;
    if (r > 0.0f && l > r) for (int k = 0; k < 3; ++k) at[k] -= d[k] / l * r;
    return true;
}

// Is somebody's blow still on its way there? On a host `who` is known.
bool Onlook::swinging(int who, const float near_to[3]) const {
    for (const auto& s : seen_) {
        if (!s.second.here || s.second.landed || (who && s.first != who)) continue;
        if (who || off(s.second.at, near_to) < tool_of(s.second.with).reach_m + 4.0f) return true;
    }
    return false;
}

void Onlook::changes() {
    for (size_t i = 0; i < changes_.size();) {
        Change& c = changes_[i];
        const double age = now_ - c.born;
        const float* where = knows_ ? c.what.point : c.what.of == Of::Creature ? c.what.mob.pos : c.what.at;
        bool done = age > kPutDown || off(where, ear_) > kNear;
        if (!done && !swinging(c.by, where)) {
            float at[3], fwd[3] = {0, 0, 1}, up[3] = {0, 1, 0};
            Blow* by = nullptr;
            if (knows_) {
                // It was so, whether or not they were seen to.
                for (Blow& b : blows_) if (b.who == c.by && now_ - b.at < 0.5) by = &b;
                copy(c.what.point, at);
                // Which way a blow at wood or a piece went is not asked with it: as they were seen to swing.
                copy(by ? by->fwd : c.dir, fwd);
                const float yaw = std::atan2(fwd[0], fwd[2]);
                ways(yaw, std::asin((std::max)(-1.0f, (std::min)(1.0f, fwd[1]))), fwd, up);
                raise(by, c, at, fwd, up);
                result(c, at, fwd);
                done = true;
            } else {
                const auto own = mine_.find(key(c.what));
                const bool ours = own != mine_.end() && now_ - own->second.when < 2.0;
                if (ours && own->second.open > 0) { ++i; continue; }           // whose doing it was is on its way
                bool seen = false;
                for (size_t k = blows_.size(); k-- > 0 && !by;) {
                    Blow& b = blows_[k];
                    if (c.born - b.at > kSwung) break;
                    for (int j = 0; j < 3; ++j) at[j] = b.eye[j] + b.fwd[j];
                    const bool like = about(b, c, at);
                    seen = c.what.of == Of::Ground ? b.dug && off(c.what.at, b.eye) < tool_of(b.item).reach_m + 1.5f : b.hits.count(key(c.what)) != 0;
                    if (seen || (like && !ours && !(c.afflicted && c.lost < 3.0f))) by = &b;
                }
                if (by) {
                    if (!seen) {
                        raise(by, c, at, by->fwd, by->up);
                        by->hits.insert(key(c.what));
                        by->dug = by->dug || c.what.of == Of::Ground;
                    }
                    if (!(ours && own->second.took > own->second.when - 1.0e-6)) result(c, at, by->fwd);
                    done = true;
                } else if (c.what.of == Of::Creature && !ours) {
                    // Something thrown, or another creature.
                    for (const auto& f : flights_) {
                        const float mid[3] = {c.what.mob.pos[0], c.what.mob.pos[1] + 0.7f, c.what.mob.pos[2]};
                        if (done || now_ - f.second.seen > 0.4 || off(f.second.at, mid) > 2.0f || !f.second.moved) continue;
                        const float v = (std::max)(0.1f, len(f.second.v)), dir[3] = {f.second.v[0] / v, f.second.v[1] / v, f.second.v[2] / v};
                        shows.blood(f.second.at, dir);
                        shows.flesh(f.second.at, 0.7f);
                        if (struck) struck(c.what.mob.id, f.second.at, dir);
                        done = true;
                    }
                    if (!done && c.what.r > 0.0f) {                              // `creatures` saw one strike it
                        float rad = 0.4f, tall = 1.8f;
                        mobs::body_capsule(s_.creatures->table()->kinds[size_t(c.what.mob.kind)].size, rad, tall);
                        const float mid[3] = {c.what.mob.pos[0], c.what.mob.pos[1] + 0.6f * tall, c.what.mob.pos[2]};
                        shows.bitten(mid);
                        if (struck) struck(c.what.mob.id, mid, c.dir);
                        done = true;
                    }
                }
            }
        }
        if (done) changes_.erase(changes_.begin() + std::ptrdiff_t(i));
        else ++i;
    }
}

// --- the creatures, in a copy ------------------------------------------------------------------

void Onlook::creatures(const Picture& pic) {
    for (auto& b : beasts_) b.second.here = false;
    const std::vector<mobs::Mob>& all = pic.mobs();
    auto lost = [&](const mobs::Mob& m, float health, bool died, bool afflicted) {
        if (changes_.size() > 256) return;
        Change c;
        c.born = now_;
        c.what.of = Of::Creature;
        c.what.key = m.serial;
        c.what.mob = m;
        c.gone = died;
        c.lost = health;
        c.afflicted = afflicted;
        // By another of them, whose blow has just come down on it.
        for (size_t i = 0; i < all.size(); ++i) {
            const Picture::Body& b = pic.bodies()[i];
            if (all[i].serial == m.serial || !b.blow || b.at != 0 || b.lands > 0.0f || b.lands < -0.5f) continue;
            const mobs::CreatureKind& K = s_.creatures->table()->kinds[size_t(all[i].kind)];
            if (off(all[i].pos, m.pos) > K.attack.reach_m + K.attack.leap_m + 1.5f) continue;
            c.what.r = 1.0f;
            for (int k = 0; k < 3; ++k) c.dir[k] = m.pos[k] - all[i].pos[k];
        }
        changes_.push_back(c);
    };
    for (size_t i = 0; i < all.size(); ++i) {
        const mobs::Mob& m = all[i];
        const Picture::Body& b = pic.bodies()[i];
        const bool fresh = beasts_.find(m.serial) == beasts_.end();
        Beast& was = beasts_[m.serial];
        const auto q = pic.suffering().find(m.id);
        if (!fresh && m.health < was.mob.health - 1.0e-3f) lost(m, was.mob.health - m.health, false, q != pic.suffering().end());
        if (!fresh && b.staggered && off(m.pos, ear_) < kNear) shows.creature_staggers(m.pos);
        was.mob = m;
        was.here = true;
        was.gone = -1.0;
    }
    for (auto it = beasts_.begin(); it != beasts_.end();) {
        Beast& b = it->second;
        if (!b.here && b.gone < 0.0) {
            b.gone = now_;
            for (const Picture::Death& d : pic.deaths()) if (d.dead.serial == it->first) lost(b.mob, b.mob.health, true, false);
        }
        it = !b.here && now_ - b.gone > 1.0 ? beasts_.erase(it) : std::next(it);
    }
}

// --- what has been thrown, in a copy ---------------------------------------------------------------

void Onlook::flights(const Picture& pic, float dt) {
    for (auto& f : flights_) f.second.here = false;
    auto look = [&](const Drops::Drop& d) {
        if (d.shape != Drops::Shape::Held || d.gib || d.pulled || d.going) return;
        const bool fresh = flights_.find(d.id) == flights_.end();
        Flight& f = flights_[d.id];
        float v[3] = {0, 0, 0};
        if (!fresh && !d.cut) for (int k = 0; k < 3; ++k) v[k] = (d.pos[k] - f.at[k]) / dt;
        const float sp = len(v), was = len(f.v);
        const bool far_off = off(d.pos, ear_) > kNear;
        if (!fresh && d.stuck && !f.stuck && f.moved && !far_off) {
            const float s = (std::max)(1.0f, was), back[3] = {-f.v[0] / s, -f.v[1] / s + 0.6f, -f.v[2] / s};
            shows.lands(d.tip, back, was, true);
        } else if (!fresh && !d.stuck && !d.point && f.moved && was > 1.5f && now_ - f.knocked > 0.15) {
            // What nothing in the air does to a thing: it has met something.
            const float turn[3] = {v[0] - f.v[0], v[1] - f.v[1] + 9.81f * dt, v[2] - f.v[2]};
            if (len(turn) > 2.0f && !far_off) { shows.lands(d.pos, v, was, false); f.knocked = now_; }
        }
        f.stuck = d.stuck;
        f.moved = sp > 0.5f || (f.moved && sp > 0.05f);
        if (f.moved) f.seen = now_;
        copy(v, f.v);
        copy(d.pos, f.at);
        f.here = true;
    };
    for (const Drops::Drop& d : pic.drops.drops()) if (d.stays_s <= 0.0f) look(d);
    for (const Drops::Drop& d : s_.world->drops().drops()) if (d.stays_s > 0.0f) look(d);      // arrows, each machine's own
    for (auto it = flights_.begin(); it != flights_.end();) it = !it->second.here && now_ - it->second.seen > 1.0 ? flights_.erase(it) : std::next(it);
}

// --- a person ------------------------------------------------------------------------------------------

void Onlook::person(const Person& p, float dt) {
    Seen& s = seen_[p.id];
    const bool fresh = !s.here || s.cuts != p.cuts, near_by = off(p.at, ear_) < kNear;
    const Act before = fresh ? Act::None : s.act;
    s.hand = p.is.hand;
    float fwd[3], up[3];
    ways(p.yaw, p.pitch, fwd, up);
    const float hand[3] = {p.at[0] + 0.5f * fwd[0], p.at[1] + kHead + 0.5f * fwd[1], p.at[2] + 0.5f * fwd[2]};
    const bool staggers = p.stagger >= 0.0f;

    // A SWING, landing when its clock says. One whose last words were lost lands all the same.
    if (p.act == Act::Swing) {
        // By its own clock and not by when it was here: a picture that took long is not another swing.
        const bool another = p.began || !s.here || p.act_t < s.swung - 0.1f;
        s.began = now_ - double(p.act_t);
        s.swung = p.act_t;
        if (another) {
            s.with = p.with;
            s.landed = double(p.act_t) > double(tool_of(p.with).impact_s) + kLate;
        }
    }
    copy(p.at, s.at);
    s.yaw = p.yaw;
    s.pitch = p.act == Act::Swing ? p.pitch : s.pitch;
    if (!s.landed && (staggers || p.act == Act::Dodge)) s.landed = true;       // it never did
    if (!s.landed && now_ - s.began >= double(tool_of(s.with).impact_s) - 1.0e-4) {
        s.landed = true;
        if (near_by && now_ - s.began < double(tool_of(s.with).impact_s) + 0.6) {
            Person q = p;
            q.with = s.with;
            q.pitch = s.pitch;
            Blow b = blow_of(q);
            lands(b);
        }
    }
    const double age = double(p.act_t);
    if (near_by && p.began && age < kLate) {
        if (p.act == Act::Thrown) shows.threw(hand);
        if (p.act == Act::Dodge) shows.leapt(p.at);
        if (p.act == Act::Loosed) { shows.loosed(hand); if (arrow && !knows_) arrow(p, p.with, before == Act::Draw ? s.drawn : 1.0f); }
    }
    if (p.act == Act::Draw) {
        if (near_by && !fresh && before != Act::Draw && p.act_t < 0.5f) shows.drew(p.at);
        s.drawn = p.act_t;
    }
    if (!knows_) {
        // What a blow at them met. The host is told, and shows it as it is.
        if (near_by && p.staggered && !fresh) shows.staggered(p.at);
        if (near_by && p.act == Act::Flinch && p.began && age < kLate) shows.hurt(p.at);
        if (p.act == Act::Guard) {
            const double met = now_ - age;
            if (before != Act::Guard) { s.guard_up = now_; s.guard_met = met; }
            else if (met > s.guard_met + 0.1) {
                if (near_by && age < kLate) shows.guarded(p.at, p.yaw, met - s.guard_up < double(s_.items->tuning.guard.parry_s) + 0.04);
                s.guard_met = met;
            }
        }
    }
    s.act = p.act;
    s.staggers = staggers;
    if (fresh) { s.half = -1; s.walked = 0.0f; s.grounded = p.grounded; s.peak = p.at[1]; }
    else if (near_by && dt > 0.0f) feet(p, s, dt);
    s.cuts = p.cuts;
    s.here = true;
}

// Where they go, and how it sounds.
void Onlook::feet(const Person& p, Seen& s, float dt) {
    const float sea = s_.world->ground().params().sea_level;
    const bool afloat = p.swimming, wet = p.on == 0 && p.at[1] < sea - 0.1f;
    const bool air = !p.grounded && !afloat && !wet && p.on == 0;
    if (air) {
        // How fast they go up is not known in the first picture of it.
        s.aloft = s.grounded ? 0.0f : s.aloft + dt;
        if (s.aloft < 0.25f && p.vertical > 2.0f && p.act != Act::Dodge) { shows.leapt(p.at); s.aloft = 1.0f; }
        s.peak = s.grounded ? p.at[1] : (std::max)(s.peak, p.at[1]);
    } else if (!s.grounded && !afloat && !wet && p.on == 0 && s.peak - p.at[1] > kLanding) shows.landed(p.at, s.peak - p.at[1]);
    s.grounded = !air;
    if (afloat && p.speed > 0.3f) {
        if ((s.stroke += dt) > 0.9f) {
            s.stroke = 0.0f;
            const float at[3] = {p.at[0], sea + 0.05f, p.at[2]};
            shows.stroke(at, (std::min)(1.0f, p.speed / 1.5f));
        }
    } else s.stroke = 0.45f;
    if (air || afloat || wet || p.crouched || p.stagger >= 0.0f || p.act == Act::Dodge || p.act == Act::Abed || p.speed < 0.4f) { s.half = -1; s.walked = 0.0f; return; }
    bool step = false;
    const float ph = phase ? phase(p.id) : -1.0f;
    if (ph >= 0.0f) {
        const int now = int(ph * 2.0f) & 1;
        step = s.half >= 0 && now != s.half;
        s.half = now;
    } else if ((s.walked += p.speed * dt) >= 0.8f) { step = true; s.walked = 0.0f; }
    if (!step) return;
    bool wood = p.on != 0;
    if (!wood && s_.builds && s_.builds->table()) {
        float lo = 1e30f, hi = -1e30f;
        s_.builds->column_span(p.at[0] - 0.25f, p.at[2] - 0.25f, 0.5f, 1, &lo, &hi);
        wood = hi > -1e29f && std::fabs(p.at[1] - hi) < 0.35f;
    }
    const float l = std::sqrt(1.36f), back[3] = {-0.6f * std::sin(p.yaw) / l, 1.0f / l, -0.6f * std::cos(p.yaw) / l};
    shows.step(p.at, back, gait ? gait(p.speed) : 50.0f, wood);
}

void Onlook::update(float dt, const float ear[3], const std::vector<Person>& people, const Picture* pic) {
    if (dt <= 0.0f || !shapes_ || !shapes_->ready() || !s_.items || !s_.felling) return;
    now_ += double(dt);
    copy(ear, ear_);
    // The creatures first: what one has lost is of the moment its striker is seen at.
    if (pic && !knows_) { creatures(*pic); flights(*pic, dt); }
    std::set<int> there;
    for (const Person& p : people) {
        if (p.id == me) continue;
        there.insert(p.id);
        person(p, dt);
    }
    for (auto it = seen_.begin(); it != seen_.end();) it = there.count(it->first) ? std::next(it) : seen_.erase(it);
    changes();
    while (!blows_.empty() && now_ - blows_.front().at > 2.5) blows_.erase(blows_.begin());
    while (!placing_.empty() && now_ - placing_.front().first > 5.0) placing_.erase(placing_.begin());
    for (auto it = mine_.begin(); it != mine_.end();) it = now_ - it->second.when > 5.0 ? mine_.erase(it) : std::next(it);
}

}  // namespace server
}  // namespace engine
