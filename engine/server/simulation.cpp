#include "engine/server/simulation.h"

#include "engine/build/structures.h"
#include "engine/damage.h"
#include "engine/physics/physics_world.h"
#include "engine/world/game_world.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace engine {
namespace server {

bool Simulation::load_table(GameWorld& world, const char* path, std::string& error) {
    world_ = &world;
    creatures_ok = table.load(path, world.ground().table(), error);
    if (!creatures_ok) return false;
    creatures.set_table(&table);
    creatures.set_world(world.ground().field_id());
    combat.set_table(&table);
    return true;
}

bool Simulation::init_nav(GameWorld& world, build::Structures& builds, int threads, std::string& error) {
    world_ = &world;
    builds_ = &builds;
    const SeedGround& wg = world.ground();
    nav_ok = nav.init(&wg.world(), &wg.params(), &wg.table(), table.zones.size_m, threads, error);
    if (!nav_ok) return false;
    nav.set_gather([this](nav::TileInput& in) { gather(in); });
    // Not before what is stamped into it has streamed in.
    nav.set_ready([this] {
        return (!(trees_on ? trees_on() : true) || world_->tree_field().settled()) && world_->rock_field().settled();
    });
    return true;
}

bool Simulation::init_minds(PhysicsWorld& physics, std::string& error) {
    physics_ = &physics;
    const float sea = world_->ground().table().sea_level;
    // A blow commits (docs/adr-031), a stagger holds.
    loco.held = [this](uint32_t id) { return combat.committed(id) || combat.staggered(id); };
    // One that presses its blow (docs/adr-035) turns and goes at whoever it is for.
    loco.drive = [this](const mobs::Mob& m, const std::vector<mobs::Mob>& live, float& yaw, float& speed) {
        if (!combat.winding_up(m.id) || !targets) return false;
        return combat.drive(m, live, targets(), yaw, speed);
    };
    loco.set(&table, nav_ok ? &nav : nullptr, &physics, sea);
    if (!creatures_ok) return true;
    minds.set_sea(sea);
    minds_ok = minds.init(&table, &creatures, &loco, nav_ok ? &nav : nullptr, &combat, error);
    loco.skip_wander.assign(table.kinds.size(), false);
    for (size_t k = 0; k < table.kinds.size(); ++k) loco.skip_wander[k] = minds.scripted(int(k));
    return minds_ok;
}

void Simulation::init_bodies(GameWorld& world, PhysicsWorld& physics) {
    world_ = &world;
    physics_ = &physics;
    felling.init(&world, &props, &physics);
    // WHAT LIES BY A WORKBENCH STAYS: that is somebody's camp.
    world.drops().set_keep([this](const float at[3]) {
        int level = 0;
        return built() && !world_->drops().tuning().keep_by.empty() && builds_->station_for(world_->drops().tuning().keep_by, at, at, level) != 0;
    });
    cover_.set_solid([this](const float p[3]) { return world_->edited_density(p[0], p[1], p[2]) > 0.0f; });
    // WHAT A CREATURE'S BLOW MEETS FIRST (ADR-009 decision 12): one at somebody
    // behind a door breaks the door, with no line in any script. One swing, one
    // target: a player nearer than the piece keeps it (`d` is under 0 where they
    // were not going to be hit at all).
    combat.set_build_probe([this](const float from[3], const float dir[3], float reach, float damage, float d, int player) {
        if (vessels && vessels(from, dir, reach, damage, d, player)) return true;
        uint32_t id = 0;
        float dist = 0.0f;
        if (!built() || !builds_->aim(from, dir, from, reach, id, dist)) return false;
        if (d >= 0.0f && d <= dist) return false;
        if (take_blow(id, damage) && effects.pieces_down) effects.pieces_down(1, false);
        return true;
    });
}

void Simulation::step_own_bodies(float dt, float left) {
    physics_->update_bodies(dt, left);
    bodies_stepped += double(dt);
    world_->drops().update(dt, world_->game_time());
}

void Simulation::step_bodies(float dt, float left) {
    physics_->update_bodies(dt, left);
    bodies_stepped += double(dt);
    trees_on_builds();
    felling.step(dt);
    spend_build_hits();
    // The wood a round of firewood leaves (ADR-009 decision 12b).
    for (const TreeFelling::Dropped& g : felling.dropped())
        world_->drops().add(felling.tuning().wood_item, g.wood, g.pos, world_->game_time());
    felling.clear_dropped();
    for (const TreeFelling::Fruit& g : felling.fruit()) {
        const float spin[3] = {1.1f, 0.4f, -0.8f};
        world_->drops().throw_out(g.item, g.count, g.pos, g.vel, spin, world_->game_time());
    }
    felling.clear_fruit();
    world_->drops().update(dt, world_->game_time());
    for (size_t i = 0; i < owed_.size();) {
        if ((owed_[i].t += dt) < owed_[i].waits) { ++i; continue; }
        const Owed o = owed_[i];
        owed_.erase(owed_.begin() + std::ptrdiff_t(i));
        throw_loot(o.dead);
    }
}

void Simulation::stream_nav(const std::vector<std::array<float, 2> >& at) {
    if (!nav_ok) return;
    std::vector<TreeFelling::Shape> sh;
    felling.shapes(sh);
    std::unordered_map<uint64_t, bool> now;
    for (const TreeFelling::Shape& f : sh) {
        if (!f.capsule) continue;
        now[f.id] = f.resting;
        const auto it = logs_.find(f.id);
        if (it != logs_.end() && it->second == f.resting) continue;
        float lo[3], hi[3];
        for (int k = 0; k < 3; ++k) {
            lo[k] = (std::min)(f.a[k], f.b[k]) - f.r;
            hi[k] = (std::max)(f.a[k], f.b[k]) + f.r;
        }
        nav.invalidate_box(lo, hi);
    }
    logs_.swap(now);
    nav.update(at, kNavRadius);
}

void Simulation::step(const Frame& f, const std::function<void(float)>& fight) {
    const float dt = float(kStep);
    poses_.clear();
    for (const mobs::Mob& m : creatures.live()) {
        Pose& p = poses_[m.serial];
        for (int k = 0; k < 3; ++k) p.before[k] = m.pos[k];
        p.yaw0 = m.yaw;
    }
    creatures.update(f.now, f.round, f.env);
    minds.update(dt, f.players, [this](const float a[3], const float b[3]) { return clear(a, b); });
    fight(dt);
    if (wander) loco.wander(dt, creatures.live(), f.now);
    loco.update(dt, creatures.live(), f.bodies);
    for (const mobs::Mob& m : creatures.live()) {
        const auto it = poses_.find(m.serial);
        if (it == poses_.end()) continue;        // it came this step: drawn where it is
        for (int k = 0; k < 3; ++k) it->second.after[k] = m.pos[k];
        it->second.yaw1 = m.yaw;
    }
    stepped += kStep;
    // Standing, or on its way (Mob::moving).
    for (mobs::Mob& m : creatures.live()) {
        float d2 = 0.0f;
        for (int k = 0; k < 3; ++k) d2 += (m.pos[k] - m.lay_pos[k]) * (m.pos[k] - m.lay_pos[k]);
        if (d2 > 0.02f * 0.02f || std::fabs(std::remainder(m.yaw - m.lay_yaw, 6.2831853f)) > 0.03f || combat.busy(m.id) || combat.staggered(m.id)) {
            for (int k = 0; k < 3; ++k) m.lay_pos[k] = m.pos[k];
            m.lay_yaw = m.yaw;
            m.quiet = 0.0f;
            m.moving = true;
        } else if (m.moving && (m.quiet += dt) >= mobs::kSettles) {
            for (int k = 0; k < 3; ++k) m.lay_pos[k] = m.pos[k];
            m.lay_yaw = m.yaw;
            m.moving = false;
        }
    }
}

void Simulation::drawn(const mobs::Mob& m, float between, float pos[3], float& yaw) const {
    for (int k = 0; k < 3; ++k) pos[k] = m.pos[k];
    yaw = m.yaw;
    if (between >= 1.0f) return;
    const auto it = poses_.find(m.serial);
    if (it == poses_.end()) return;
    const Pose& p = it->second;
    float d2 = 0.0f;
    for (int k = 0; k < 3; ++k) {
        if (p.after[k] != m.pos[k]) return;
        d2 += (p.after[k] - p.before[k]) * (p.after[k] - p.before[k]);
    }
    if (p.yaw1 != m.yaw || d2 > 4.0f) return;    // put somewhere, not walked there
    for (int k = 0; k < 3; ++k) pos[k] = p.before[k] + (p.after[k] - p.before[k]) * between;
    yaw = p.yaw1 - std::remainder(p.yaw1 - p.yaw0, 6.2831853f) * (1.0f - between);
}

// What a tile needs from the world (main thread): the trunks, rocks and
// whatever else lies in its box, what is built there, and a copy of its bricks.
void Simulation::gather(nav::TileInput& in) const {
    const float x0 = float(in.tx) * in.size - 4.0f, x1 = float(in.tx + 1) * in.size + 4.0f;
    const float z0 = float(in.tz) * in.size - 4.0f, z1 = float(in.tz + 1) * in.size + 4.0f;
    auto inside = [&](float x, float z, float r) { return x + r >= x0 && x - r <= x1 && z + r >= z0 && z - r <= z1; };
    if (props.ready() && (!trees_on || trees_on())) {
        for (const worldgen::TreeInstance& t : world_->tree_field().standing()) {
            if (!inside(t.x, t.z, 3.0f)) continue;
            const PropShapes::Species& sp = props.species[size_t(t.species)];
            nav::Obstacle o;
            o.a[0] = o.b[0] = t.x;
            o.a[2] = o.b[2] = t.z;
            o.a[1] = t.y - 0.5f;
            o.b[1] = t.y + 3.0f;
            // The trunk, widened part way to the root flare at the ground.
            o.r = props.tree(t).trunk_radius * (t.height / sp.nominal_height) * (1.0f + 0.4f * sp.roots);
            in.obstacles.push_back(o);
        }
    }
    for (const worldgen::RockInstance& rk : world_->rock_field().rocks()) {
        if (!inside(rk.x, rk.z, rk.size)) continue;
        nav::Obstacle o;
        o.a[0] = o.b[0] = rk.x;
        o.a[2] = o.b[2] = rk.z;
        o.a[1] = rk.ground - 0.5f;
        // Boulders are flattened balls, outcrops a wide low box; the tall
        // families (ADR-021 6c: standing stones, columns) take their model's
        // own height and reach, or a menhir would be a knee-high obstacle.
        const int fam = props.family(rk.kind);
        if (fam >= kRockStanding && !props.rocks.empty()) {
            const PropShapes::Rock& rm = props.rocks[rock_model(fam, rk.variant)];
            o.b[1] = rk.y + rk.size * rm.height;
            o.r = rk.size * (std::max)(0.5f, rm.radius);
        } else {
            o.b[1] = rk.y + rk.size * (fam == kRockBoulder ? 0.6f : 0.45f);
            o.r = rk.size * 0.5f;
        }
        in.obstacles.push_back(o);
    }
    // Stumps, and logs lying still: one that rolls is steered round, and is in
    // it when it stops.
    std::vector<TreeFelling::Shape> sh;
    felling.shapes(sh);
    for (const TreeFelling::Shape& f : sh) {
        if ((f.capsule && !f.resting) || !inside(f.a[0], f.a[2], f.r + 20.0f)) continue;
        nav::Obstacle o;
        o.capsule = f.capsule;
        std::copy(f.a, f.a + 3, o.a);
        std::copy(f.b, f.b + 3, o.b);
        o.r = f.r;
        in.obstacles.push_back(o);
    }
    if (more_obstacles) more_obstacles(in);
    // What has been built (ADR-009 decision 8): the hulls, in the world, for
    // the worker to rasterise. Gathered here, as the trunks and the bricks are,
    // so the worker never touches the piece map while a placement changes it.
    {
        const float blo[3] = {x0, -1e5f, z0}, bhi[3] = {x1, 1e5f, z1};
        builds_->hull_triangles(blo, bhi, in.build_verts, in.build_tris);
    }
    const float brick_m = float(kBrickSide) * kEditVoxel;
    for (const auto& b : world_->edits().all()) {
        const float bx = float(b.first.x) * brick_m, bz = float(b.first.z) * brick_m;
        if (bx + brick_m < x0 || bx > x1 || bz + brick_m < z0 || bz > z1) continue;
        in.bricks.push_back(std::make_pair(b.first, std::make_shared<Brick>(b.second)));
    }
}

// The blended weight of biome b at (x, z): layer 4's own weights.
float Simulation::biome_weight(float x, float z, int b) const {
    const SeedGround& wg = world_->ground();
    int bio[4];
    float bw[4];
    const int n = worldgen::biome_mix(wg.world(), wg.params(), x, z, bio, bw);
    float s = 0.0f;
    for (int i = 0; i < n; ++i)
        if (bio[i] == b) s += bw[i];
    return s;
}

// Ground a creature can stand on at (x, z). On the navmesh where it has a tile
// (walkable, dry): a creature spawns where it can walk, edits, trunks, rocks and
// logs included. Elsewhere the 2.5D generated height: dry, under a 0.6 slope, out
// of channels and cave mouths, and not on a prop where physics has them.
bool Simulation::ground(float x, float z, float& y) const {
    const SeedGround& wg = world_->ground();
    y = wg.height(x, z);
    if (nav_ok && nav.has_tile(x, z)) {
        const float p[3] = {x, y, z}, ext[3] = {0.3f, 4.0f, 0.3f};
        float q[3];
        if (!nav.nearest(p, ext, nav::kFlagWalk, q)) return false;
        if (std::fabs(q[0] - x) > 0.3f || std::fabs(q[2] - z) > 0.3f) return false;
        y = q[1];
        return true;
    }
    if (y < wg.table().sea_level + 0.3f) return false;
    if (slope(x, z) > 0.6f) return false;
    float rw = 0.0f, rd = 0.0f;
    const float rdist = worldgen::nearest_river(wg.world(), wg.params(), x, z, rw, rd);   // rw set by the call: read after
    if (rdist < rw + 1.5f) return false;
    if (worldgen::cave_mouth_near(wg.world(), x, z, 4.0f)) return false;
    const float from[3] = {x, y + 3.0f, z}, down[3] = {0.0f, -1.0f, 0.0f};
    int prop = 0;
    if (physics_ && physics_->probe_ray(from, down, 6.0f, prop) >= 0.0f && prop) return false;
    return true;
}

// The generated ground's gradient at (x, z), rise over run, over a metre
// either way: what a spawn rule's `slope` reads (ADR-017 decision 7).
float Simulation::slope(float x, float z) const {
    const SeedGround& wg = world_->ground();
    const float e = 1.0f;
    const float gx = (wg.height(x + e, z) - wg.height(x - e, z)) / (2.0f * e);
    const float gz = (wg.height(x, z + e) - wg.height(x, z - e)) / (2.0f * e);
    return std::sqrt(gx * gx + gz * gz);
}

// Whether a standing trunk is within r of (x, z): a herd that wants open ground
// (`clear_of_trees_m`). The streamed trees only, which is all of them near a
// player, where creatures spawn.
bool Simulation::trees_within(float x, float z, float r) const {
    if (trees_on && !trees_on()) return false;
    const float r2 = r * r;
    for (const worldgen::TreeInstance& t : world_->tree_field().standing()) {
        const float dx = t.x - x, dz = t.z - z;
        if (dx * dx + dz * dz < r2) return true;
    }
    return false;
}

// INTERACTABLE PIECES (PieceDef::interactable: a workbench, a bed, a campfire,
// a spit), kept from the structures' generation, so the spawner's test is a
// short list and not every piece.
const std::vector<std::array<float, 3> >& Simulation::camp_points() {
    if (!builds_ || !builds_->table()) { camp_.clear(); return camp_; }
    if (camp_gen_ != builds_->generation()) {
        camp_gen_ = builds_->generation();
        camp_.clear();
        const build::PieceTable& t = *builds_->table();
        for (const build::Placed& q : builds_->pieces())
            if (int(q.type) < t.size() && t[int(q.type)].interactable)
                camp_.push_back({{q.pos[0], q.pos[1], q.pos[2]}});
    }
    return camp_;
}

bool Simulation::build_within(float x, float z, float r) {
    for (const std::array<float, 3>& p : camp_points()) {
        const float dx = p[0] - x, dz = p[2] - z;
        if (dx * dx + dz * dz < r * r) return true;
    }
    return false;
}

bool Simulation::clear(const float a[3], const float b[3]) const {
    const float d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (len < 0.5f) return true;
    const float dir[3] = {d[0] / len, d[1] / len, d[2] / len};
    int prop = 0;
    return physics_->probe_ray(a, dir, len - 0.3f, prop) < 0.0f;
}

// The way their body faces, widely, and the generated ground's own height along
// the line: physics may have no ground there.
bool Simulation::could_see(const float feet[3], float yaw, const float head[3]) const {
    const float eye[3] = {feet[0], feet[1] + 1.6f, feet[2]};
    const float d[3] = {head[0] - eye[0], head[1] - eye[1], head[2] - eye[2]};
    const float flat = std::hypot(d[0], d[2]);
    if (flat > kMakeOut) return false;
    if (flat > 1.0f && (d[0] * std::sin(yaw) + d[2] * std::cos(yaw)) / flat < 0.34f) return false;   // 70 degrees either side
    const SeedGround& wg = world_->ground();
    for (float s = 4.0f; s < flat; s += 4.0f) {
        const float u = s / flat;
        if (wg.height(eye[0] + d[0] * u, eye[2] + d[2] * u) > eye[1] + d[1] * u) return false;
    }
    return true;
}

}  // namespace server
}  // namespace engine
