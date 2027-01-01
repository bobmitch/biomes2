#include "engine/server/keep.h"

#include "engine/build/raft.h"
#include "engine/build/structures.h"
#include "engine/character/held_item.h"
#include "engine/mobs/combat.h"
#include "engine/physics/physics_world.h"
#include "engine/progress/world_clock.h"
#include "engine/progress/world_state.h"
#include "engine/render/water_wave.h"
#include "engine/render/wind.h"
#include "engine/rocks/mining.h"
#include "engine/save/saves.h"
#include "engine/server/company.h"
#include "engine/server/simulation.h"
#include "engine/server/story.h"
#include "engine/world/game_world.h"
#include "worldgen/generator_version.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace engine {
namespace server {

// --- a world's files ---------------------------------------------------------------------------

bool save_files(const Files& f, const std::string& dir, const std::string& name, std::string& err) {
    if (!saves::make_dirs(dir)) { err = "cannot make " + dir; return false; }
    const uint32_t fid = f.world->ground().field_id();
    saves::WorldMeta m;
    m.name = name;
    m.seed = SeedGround::world_seed;
    m.generator = worldgen::kGeneratorVersion;
    m.field_id = fid;
    m.clock = f.clock ? f.clock->seconds() : f.world->game_time();
    m.has_clock = true;
    const auto at = [&](const char* file) { return dir + "/" + file; };
    return saves::write_world_meta(dir, m, err) &&
           f.world->save_edits(at("edits.bin").c_str(), err) &&
           f.sim->felling.save(at("trees.bin").c_str(), fid, err) &&
           f.world->forage().save(at("forage.bin").c_str(), fid, err) &&
           f.world->drops().save(at("drops.bin").c_str(), fid, err) &&
           (!f.builds || f.builds->save(at("structures.bin").c_str(), fid, err)) &&
           (!f.sim->creatures_ok || f.sim->creatures.save(at("mobs.bin").c_str(), err)) &&
           (!f.state || f.state->save(at("world_state.txt").c_str(), fid, err)) &&
           (!f.story || f.story->save(at("owed.txt").c_str(), fid, err)) &&
           (!f.mining || f.mining->save(at("mined.bin").c_str(), fid, err)) &&
           (!f.vessels || f.vessels->save(at("rafts.txt"), fid, err)) &&
           (!f.save_more || f.save_more(dir, err));
}

bool save_files_whole(const Files& f, const std::string& dir, const std::string& name, std::string& err) {
    const std::string tmp = saves::saving_dir(dir);
    if (saves::path_exists(tmp)) {
        std::string e;
        saves::trash_path(tmp, e);              // a save that never finished
    }
    return save_files(f, tmp, name, err) && saves::commit_dir(tmp, dir, err);
}

Loaded load_files(const Files& f, const std::string& dir) {
    Loaded r;
    const uint32_t fid = f.world->ground().field_id();
    saves::WorldMeta m;
    std::string merr;
    if (saves::read_world_meta(dir, m, merr)) {
        r.meta = true;
        if (m.field_id != fid) {
            char buf[160];
            std::snprintf(buf, sizeof buf, "%s is world %08x (seed %llu, generator %d), this is %08x", dir.c_str(), m.field_id,
                          static_cast<unsigned long long>(m.seed), m.generator, fid);
            r.err = buf;
            r.mismatch = true;
            return r;
        }
        if (m.has_clock) {
            if (f.clock) f.clock->set(m.clock);
            f.world->set_game_time(m.clock);
            r.any = true;
        }
    }
    // `quiet`: says true for a file that is not there, and leaves nothing of the world there
    // was before.
    std::string missing;
    const auto read = [&](const char* file, bool quiet, const std::function<bool(const std::string& path, std::string& e, bool& mis)>& load) {
        const std::string path = dir + "/" + file;
        const bool there = saves::file_exists(path);
        std::string e;
        bool mis = false;
        const bool ok = load(path, e, mis);
        r.mismatch = r.mismatch || mis;
        r.any = r.any || (ok && (!quiet || there));
        if (ok) return;
        if (there && r.broken.empty()) r.broken = path + ": " + e;
        if ((there || quiet) && r.err.empty()) r.err = e;
        if (missing.empty()) missing = e;
    };
    read("edits.bin", false, [&](const std::string& p, std::string& e, bool& mis) { return f.world->load_edits(p.c_str(), e, mis); });
    read("trees.bin", false, [&](const std::string& p, std::string& e, bool& mis) { return f.sim->felling.load(p.c_str(), fid, e, mis); });
    read("forage.bin", false, [&](const std::string& p, std::string& e, bool&) { return f.world->forage().load(p.c_str(), fid, e); });
    read("drops.bin", false, [&](const std::string& p, std::string& e, bool& mis) { return f.world->drops().load(p.c_str(), fid, e, mis); });
    if (f.builds) read("structures.bin", false, [&](const std::string& p, std::string& e, bool& mis) { return f.builds->load(p.c_str(), fid, e, mis); });
    if (f.sim->creatures_ok)
        read("mobs.bin", false, [&](const std::string& p, std::string& e, bool&) {
            if (!f.sim->creatures.load(p.c_str(), e)) return false;
            f.sim->loco.clear();
            f.sim->minds.clear();
            f.sim->combat.clear();
            return true;
        });
    // None of these: a world where nothing of it has happened yet.
    if (f.state) read("world_state.txt", true, [&](const std::string& p, std::string& e, bool& mis) { return f.state->load(p.c_str(), fid, e, mis); });
    if (f.story) read("owed.txt", true, [&](const std::string& p, std::string& e, bool& mis) { return f.story->load(p.c_str(), fid, any_number(), e, mis); });
    if (f.mining) {
        read("mined.bin", true, [&](const std::string& p, std::string& e, bool& mis) { return f.mining->load(p.c_str(), fid, e, mis); });
        RockField& rocks = f.world->rock_field();
        rocks.clear_all_mined();
        for (const auto& kv : f.mining->all()) rocks.set_mined(kv.first, kv.second.left);
        rocks.commit_drops();
    }
    if (f.vessels) read("rafts.txt", true, [&](const std::string& p, std::string& e, bool&) { return f.vessels->load(p, fid, e); });
    if (f.load_more) { std::string e; if (!f.load_more(dir, e) && r.err.empty()) r.err = e; }
    if (!r.any && r.err.empty()) r.err = missing;
    return r;
}

std::string foods_unknown(const build::PieceTable& t, const player::ItemTable& items) {
    for (int i = 0; i < t.size(); ++i)
        for (const build::PieceDef::CookRule& r : t[i].cook)
            for (const std::string* id : {&r.raw, &r.cooked, &r.burnt})
                if (!id->empty() && items.find(*id) < 0)
                    return "pieces.json: " + t[i].id + " cooks with '" + *id + "', which items.json does not list";
    return "";
}
std::string drops_unknown(const mobs::CreatureTable& t, const player::ItemTable& items) {
    for (const mobs::CreatureKind& k : t.kinds) {
        if (!k.holds.empty() && (items.find(k.holds) < 0 || !items[items.find(k.holds)].held.has)) return k.id + " holds '" + k.holds + "', which has no `held` mesh";
        for (const mobs::CreatureKind::Drop& d : k.drops)
            if (items.find(d.item) < 0)
                return "creatures.json: " + k.id + " drops '" + d.item + "', which items.json does not list";
    }
    return "";
}

// --- vessels -------------------------------------------------------------------------------------

float sea_under(const GameWorld& w, const PhysicsWorld& p, float x, float z) {
    const float lvl = w.ground().params().sea_level;
    const SeaParams& sp = p.sea();
    if (!sp.on) return lvl;
    const float ground = w.ground().height(x, z);
    return lvl + ww_sea_at(x, z, sp.time, sp.sea, sp.swash, lvl - ground, ground - (lvl - 0.16f));
}

void vessel_world(build::Rafts& R, const GameWorld& w, const PhysicsWorld& p, const std::function<float(float, float)>& water) {
    build::Rafts::set_wind_range(w.weather().settings().wind_min, w.weather().settings().wind_max);
    R.set_world(
        water ? water : [&w, &p](float x, float z) { return sea_under(w, p, x, z); },
        [&w](float x, float z, float out[2]) {
            // The weather's wind times the GUST FIELD at the raft: the
            // function the grass bends in and the smoke drifts on.
            const WeatherState& s = w.weather_state();
            const float g = wind_gust_at(x, z, s.wind_dir[0], s.wind_dir[1], s.gust, s.drift[0], s.drift[1], float(w.weather_time()));
            out[0] = s.wind_dir[0] * s.wind_speed * g;
            out[1] = s.wind_dir[1] * s.wind_speed * g;
        },
        [&w](float x, float y, float z) { return w.edited_density(x, y, z) > 0.0f; },
        [&w](float x, float z, float from_y) { return w.ground_below(x, z, from_y); });
}

uint32_t Hulls::vessel_of(uint32_t body) const {
    if (!body) return 0;
    for (const auto& kv : bodies)
        for (uint32_t h : kv.second)
            if (h == body) return kv.first;
    return 0;
}

void Hulls::follow(const build::Rafts& R, PhysicsWorld& p, float dt) {
    for (const build::Raft& r : R.list()) {
        auto it = bodies.find(r.id);
        if (r.sinking) {
            if (it != bodies.end()) {
                for (uint32_t h : it->second) p.remove_body(h);
                bodies.erase(it);
            }
            continue;
        }
        // The boxes in the vessel's own frame: a ship's list, or the raft's
        // one hull box.
        std::vector<build::VesselBox> boxes = R.def(r).vessel_boxes;
        if (boxes.empty()) {
            float lo[3], hi[3];
            R.hull_box(r, lo, hi);
            build::VesselBox b;
            b.c[1] = 0.5f * (lo[1] + hi[1]);
            for (int k = 0; k < 3; ++k) b.h[k] = 0.5f * (hi[k] - lo[k]);
            boxes.push_back(b);
        }
        const bool ship = !R.def(r).vessel_boxes.empty();
        float q[4];
        R.rotation(r, q);
        if (it == bodies.end()) it = bodies.emplace(r.id, std::vector<uint32_t>()).first;
        std::vector<uint32_t>& hs = it->second;
        for (size_t i = 0; i < boxes.size(); ++i) {
            const build::VesselBox& b = boxes[i];
            float c[3], qb[4];
            R.to_world(r, b.c, c);
            // The box's own turn about the hull's vertical, then the hull's pose.
            const float qy[4] = {0.0f, std::sin(0.5f * b.yaw), 0.0f, std::cos(0.5f * b.yaw)};
            qb[0] = q[3] * qy[0] + q[0] * qy[3] + q[1] * qy[2] - q[2] * qy[1];
            qb[1] = q[3] * qy[1] - q[0] * qy[2] + q[1] * qy[3] + q[2] * qy[0];
            qb[2] = q[3] * qy[2] + q[0] * qy[1] - q[1] * qy[0] + q[2] * qy[3];
            qb[3] = q[3] * qy[3] - q[0] * qy[0] - q[1] * qy[1] - q[2] * qy[2];
            if (i >= hs.size()) {
                const uint32_t h = p.add_kinematic_box(b.h, c, qb);
                hs.push_back(h);
            } else if (hs[i]) {
                // A SHIP's colliders are PUT at her pose, with no velocity of
                // their own: the body on her deck is carried with her
                // explicitly (raft_frame), and the character is stepped
                // against the colliders before the physics system integrates
                // them -- moved there by a velocity, they would be a frame
                // behind it, and a riser running away at her speed is one a
                // walker never meets, so it never steps up onto a deck.
                p.move_kinematic(hs[i], c, qb, ship ? 0.0f : dt);
            }
        }
    }
    for (auto it = bodies.begin(); it != bodies.end();) {
        if (!R.find(it->first)) {
            for (uint32_t h : it->second) p.remove_body(h);
            it = bodies.erase(it);
        } else {
            ++it;
        }
    }
}

// --- things from a hand ---------------------------------------------------------------------------

void drop_kinds(const player::ItemTable& items, Drops& drops) {
    for (int i = 0; i < items.size(); ++i) drops.set_shape(items[i].id, Drops::Shape(items[i].drop_shape), items[i].lasts());
}

void held_bodies(const player::ItemTable& items, Drops& drops,
                 const std::function<void(int item, CharacterModel&, const float mid[3])>& made) {
    for (int i = 0; i < items.size(); ++i) {
        const player::ItemDef& d = items[i];
        // Thrown or not: any of them can be tossed out of a bag, and lies as what it is.
        const bool shaped = d.wear.shield.has || d.bow.has;      // no haft: one hull of all of it
        if (!shaped && !d.held.has) continue;
        CharacterModel m;
        if (d.wear.shield.has) build_shield(d.wear.shield, m);
        else if (d.bow.has) build_bow(d.bow, m);
        else build_held(d.held, m);
        if (m.vertices.empty()) continue;
        float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
        for (const CharacterVertex& v : m.vertices)
            for (int k = 0; k < 3; ++k) { lo[k] = (std::min)(lo[k], v.pos[k]); hi[k] = (std::max)(hi[k], v.pos[k]); }
        const player::HeldShape& H = d.held;
        auto density = [](int mat) {
            switch (mat) {
                case player::kMatStone: return 2600.0f;
                case player::kMatCopper: case player::kMatMetal: return 8500.0f;
                case player::kMatHorn: return 1300.0f;
                case player::kMatLeather: case player::kMatEmbers: return 900.0f;   // bound, pitch-soaked
                default: return 650.0f;
            }
        };
        std::vector<PhysicsWorld::HullPart> hulls(2);
        hulls[0].density = density(H.haft.material);
        for (int n = 0; n < 12; ++n) {
            const float a = float(n % 6) * 1.0471976f, r = n < 6 ? H.radius_m : H.radius_m * H.taper;
            hulls[0].pts.insert(hulls[0].pts.end(), {r * std::cos(a), n < 6 ? -H.butt_m : H.length_m, r * std::sin(a)});
        }
        hulls[1].density = density(H.head_part.material);
        if (shaped) {
            hulls[0].pts.clear();
            hulls[0].density = 650.0f;
            const size_t step = (std::max)(size_t(1), m.vertices.size() / 120);
            for (size_t n = 0; n < m.vertices.size(); n += step) hulls[0].pts.insert(hulls[0].pts.end(), m.vertices[n].pos, m.vertices[n].pos + 3);
        } else for (const CharacterVertex& v : m.vertices)
            if (v.pos[1] > H.length_m + 0.001f || std::hypot(v.pos[0], v.pos[2]) > 1.6f * H.radius_m)
                hulls[1].pts.insert(hulls[1].pts.end(), v.pos, v.pos + 3);
        if (hulls[1].pts.size() < 12) hulls.pop_back();
        // The drop's pose is of its centre of mass, which is what flies the arc.
        float mid[3] = {0.0f, 0.0f, 0.0f};
        if (!PhysicsWorld::compound_middle(hulls, mid))
            for (int k = 0; k < 3; ++k) mid[k] = 0.5f * (lo[k] + hi[k]);
        for (PhysicsWorld::HullPart& p : hulls)
            for (size_t n = 0; n < p.pts.size(); ++n) p.pts[n] -= mid[n % 3];
        for (CharacterVertex& v : m.vertices) {
            for (int k = 0; k < 3; ++k) v.pos[k] -= mid[k];
            for (int k = 0; k < 4; ++k) { v.joints[k] = 0; v.weights[k] = k == 0 ? 255 : 0; }
        }
        drops.set_held_body(d.id, hulls, d.thrown.mass_kg, d.thrown.float_kg_m3, hi[1] - mid[1],
                                         d.thrown.friction, d.thrown.bounce);
        drops.set_held_stays(d.id, d.thrown.stays_s);
        if (made) made(i, m, mid);
    }
}

bool Thrown::meet(const float a[3], const float b[3], float pad, uint32_t& id, float at[3]) const {
    if (!sim->creatures_ok) return false;
    float best = 1e9f;
    for (const mobs::Mob& m : sim->creatures.live()) {
        if (m.kind < 0 || size_t(m.kind) >= sim->table.kinds.size()) continue;
        const float dx = m.pos[0] - a[0], dy = m.pos[1] - a[1], dz = m.pos[2] - a[2];
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > 36.0f || d2 >= best) continue;
        const mobs::CreatureKind& K = sim->table.kinds[size_t(m.kind)];
        QuadHitCapsule c[3];
        const int n = mobs::creature_hit_shapes(K, m, K.scale * sim->table.level(m.stars).scale, pose ? pose(m.id) : nullptr, c);
        for (int i = 0; i < n; ++i)
            if (Drops::path_distance(a, b, c[i].a, c[i].b) <= c[i].r + pad) {
                best = d2;
                id = m.id;
                break;
            }
    }
    if (best > 1e8f) return false;
    for (int k = 0; k < 3; ++k) at[k] = b[k];
    return true;
}

player::Contact Thrown::solid_at(const float p[3]) const {
    for (const worldgen::RockInstance& r : world->rock_field().rocks()) {
        const float dx = p[0] - r.x, dy = p[1] - (r.y + 0.3f * r.size), dz = p[2] - r.z;
        const float reach = 0.75f * r.size + 0.2f;
        if (dx * dx + dy * dy + dz * dz < reach * reach) return player::kTouchOreHard;
    }
    std::vector<TreeFelling::WoodShape> ws;
    sim->felling.wood_near(p, 0.5f, ws);
    for (const TreeFelling::WoodShape& w : ws)
        if (Drops::path_distance(p, p, w.a, w.b) < w.r + 0.25f) return player::kTouchWoodHard;
    return player::kTouchPiece;
}

// What landing costs it, as a swing's would: it comes back so worn.
void Thrown::wear(const Drops::Drop& d, int item, player::Contact what, float times) {
    const player::ItemDef& def = (*items)[item];
    const float cost = def.contact_cost(items->wear, what) * times;
    if (def.durability <= 0.0f || cost <= 0.0f || player::condition_of(def, d.wear) <= 0.0f) return;
    const float now = (std::min)(1.0f, d.wear + cost / def.durability);
    world->drops().set_wear(d.id, now);
    if (player::condition_of(def, now) > 0.0f) { if (wore) wore(d, item, cost); }
    else if (broke) broke(d, item);
}

bool Thrown::strike(const Drops::Drop& d, uint32_t creature, const float at[3], const float dir[3], const player::ToolStats& t) {
    if (!sim->creatures_ok || !sim->creatures.find_live(creature) || t.flesh() <= 0.0f) return false;
    Simulation::Strike s;
    s.id = creature;
    s.by = d.thrower;
    s.damage = t.flesh();
    s.types = t.types;
    s.poise = t.poise;
    s.sneak_mult = t.sneak_mult;
    for (int c = 0; c < kConditions; ++c) s.builds[c] = t.builds[c];
    for (int k = 0; k < 3; ++k) { s.point[k] = at[k]; s.dir[k] = dir[k]; s.from[k] = at[k] - 2.0f * dir[k]; }
    return sim->strike(s).landed;
}

void Thrown::step(float dt, const std::vector<std::array<float, 3> >& near) {
    Drops& D = world->drops();
    if (!D.ready() || !items) return;
    look_ += dt;
    const bool look = look_ >= 0.5f;
    if (look) look_ = 0.0f;
    const auto by_somebody = [&](const float p[3]) {
        for (const std::array<float, 3>& n : near) {
            const float dx = p[0] - n[0], dz = p[2] - n[2];
            if (dx * dx + dz * dz <= 25.0f * 25.0f) return true;
        }
        return false;
    };
    // Copied out first: a blow can kill, and a kill adds drops to the list.
    held_.clear();
    for (const Drops::Drop& d : D.drops())
        if (d.shape == Drops::Shape::Held && !d.going && !d.pulled) held_.push_back(d);
    for (const Drops::Drop& d : held_) {
        const int it = items->find(d.item);
        if (it < 0) continue;
        if (d.stuck && !d.swept) {
            // STUCK IN SOMETHING, while it is there: ground at its point, or
            // anything physics holds. Two seconds of looks, since after a load
            // the colliders come in a little later than it does. One too high to
            // reach works loose by itself: a weapon must not be lost up a tree.
            if (!look || !by_somebody(d.pos)) continue;
            const float y[3] = {0.0f, 1.0f, 0.0f};
            float dir[3], n[3], a[3], b[3], tip[3];
            build::piece_dir(d.rot, y, dir);
            const float reach = D.held_reach(d.item);
            for (int k = 0; k < 3; ++k) { tip[k] = d.pos[k] + dir[k] * reach; a[k] = tip[k] - dir[k] * 0.4f; b[k] = tip[k] + dir[k] * 0.3f; }
            const bool held_up = world->ground_below(tip[0], tip[2], tip[1] + 0.3f) > tip[1] - 0.15f ||
                                 physics->point_ray(a, b, n) >= 0.0f;
            D.note_look(d.id, held_up);
            const bool high = d.pos[1] - world->ground_below(d.pos[0], d.pos[2], d.pos[1]) > 2.6f;
            if ((!held_up && d.unheld >= 3) || (high && d.still_t > 3.0f && d.stays_s <= 0.0f)) D.wake_held(d.id);
            continue;
        }
        if (!d.flying && !d.swept) {
            // WHAT IT LAY ON HAS GONE -- dug away, taken down, sailed off --
            // so it falls.
            if (look && by_somebody(d.pos) &&
                world->ground_below(d.pos[0], d.pos[2], d.pos[1] + 0.5f) < d.pos[1] - 0.6f) {
                const float down[3] = {0.0f, -1.0f, 0.0f};
                int prop = 0;
                if (physics->probe_ray(d.pos, down, 0.6f, prop) < 0.0f) D.wake_held(d.id);
            }
            continue;
        }
        float lin[3] = {d.fly_v[0], d.fly_v[1], d.fly_v[2]}, ang[3] = {0, 0, 0};
        if (!d.swept) physics->body_velocity(d.body, lin, ang);
        const float speed = std::sqrt(lin[0] * lin[0] + lin[1] * lin[1] + lin[2] * lin[2]);
        // ITS BLOW, once, and only on the flight it was thrown on.
        uint32_t who = 0;
        float at[3];
        // A spear's point, even on the frame it stuck in what is behind them.
        const bool armed = !d.struck && speed > 0.5f && (d.swept || Drops::untouched(d));
        if (armed && (d.swept ? meet(d.tip0, d.tip, kPoint, who, at) : meet(d.prev, d.pos, kWide, who, at))) {
            const player::ThrowStats& t = (*items)[it].thrown;
            player::ToolStats blow;
            blow.sneak_mult = (*items)[it].tool.sneak_mult;
            blow.types = (*items)[it].tool.types;
            for (int c = 0; c < kConditions; ++c)
                blow.builds[c] = c == kBurning && !d.lit ? 0.0f
                               : (*items)[it].tool.builds[c] * (t.damage > 0.0f ? (std::min)(1.0f, player::throw_damage(t, speed) / t.damage) : 1.0f);
            blow.poise = player::throw_poise(t, speed);
            const mobs::Mob* m = sim->creatures_ok ? sim->creatures.find_live(who) : nullptr;
            const float hide = m ? sim->table.kinds[size_t(m->kind)].hide : 1.0f;
            blow.damage = player::throw_damage(t, speed) * items->wear.strength(player::condition_of((*items)[it], d.wear)) * (skill ? skill(d, it) : 1.0f);
            const float dir[3] = {lin[0] / speed, lin[1] / speed, lin[2] / speed};
            if (met) met(d, at);
            // An arrow stays in it, and goes where it goes (before the blow: a kill
            // makes a body of it, which keeps its id).
            if (t.stays_s > 0.0f && (!stays || stays(who, it, d))) D.take(d.id, 0);
            else D.spend_blow(d.id);
            if (strikes ? strikes(d, it, who, at, dir, blow) : strike(d, who, at, dir, blow)) wear(d, it, player::kTouchFlesh, hide);
            continue;
        }
        if (d.swept) {
            if (d.stuck) {
                // The ground, or a thing with a body of its own under the point.
                const float s[3] = {d.tip[0] - d.tip0[0], d.tip[1] - d.tip0[1], d.tip[2] - d.tip0[2]};
                const float l = std::sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
                int prop = 0;
                if (l > 1e-4f) {
                    const float way[3] = {s[0] / l, s[1] / l, s[2] / l};
                    physics->probe_ray(d.tip0, way, l + 0.05f, prop);
                }
                wear(d, it, prop ? solid_at(d.tip) : player::kTouchGround, 1.0f);
                const float back[3] = {-lin[0] / speed, -lin[1] / speed + 0.6f, -lin[2] / speed};
                if (landed) landed(d, d.tip, back, speed, true);
            }
            continue;
        }
        if (d.free_t == 0.0f && speed > 0.4f && landed) landed(d, d.pos, lin, speed, false);
        if (d.lit && physics->in_water(d.body)) {
            D.douse(d.id);
            if (doused) doused(d, it);
        }
    }
}

}  // namespace server
}  // namespace engine
