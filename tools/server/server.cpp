// ---------------------------------------------------------------------------
// THE SERVER, as far as it goes (docs/adr-036-multiplayer.md phase 3, step 2):
// a program with no window and no graphics that opens a world's save and keeps
// it running -- the ground and what was dug from it, the trees and rocks, the
// logs of the felled, the plants, what lies on the ground, what is built, the
// creatures, the clock and the weather. It is the game's own GameWorld and Simulation, and it is what
// will become the dedicated server.
//
//   server <world folder> [--seconds <n>]   open it and run (until Ctrl-C)
//   server --self-test [part]               a world made, saved, opened and
//                                           compared; exit code = failures. One
//                                           part alone: world, creatures, felling
//                                           or hits (they can run side by side)
//
// It NEVER WRITES a save it opened. Nobody can join it yet: one person stands at
// the start so there is somewhere for the world to be awake, and a blow that
// lands on them is only counted (the one it lands on is to judge it, on their
// own machine). It names the files of the save it does not read. Run it from the repository root, as the engine is.
// ---------------------------------------------------------------------------
#include "engine/build/structures.h"
#include "engine/physics/physics_world.h"
#include "engine/player/items.h"
#include "engine/player/recipes.h"
#include "engine/progress/world_clock.h"
#include "engine/rocks/mining.h"
#include "engine/save/saves.h"
#include "engine/server/ground_world.h"
#include "engine/server/simulation.h"
#include "engine/world/game_world.h"
#include "engine/world/prop_shapes.h"
#include "worldgen/generator_version.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

using engine::GameWorld;
using Clock = std::chrono::steady_clock;

double ms_since(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

// A server needs what can be touched, not what can be seen, so this is far under
// the renderer's draw distances: GameWorld::kPeopleReach round everybody. (The
// plants go round the first of them alone: see gaps.md.)
using engine::server::kStep;

// Somebody in the world, as far as the simulation is told of them.
struct Person {
    int id = 1;
    float feet[3] = {0.0f, 0.0f, 0.0f};
    float yaw = 0.0f;
    float level_db = 60.0f;      // a jog, in daylight
    float visibility = 1.0f, lux = 50000.0f;
    int blows = 0;               // landed on them, for them to judge
    int trees = 0;               // ... and trees that came down on them
};

struct Server {
    // In this order: what is built on something is declared after it.
    GameWorld world;
    engine::PhysicsWorld physics;
    engine::build::PieceTable pieces;
    engine::build::Structures builds;
    engine::server::Simulation sim;
    engine::server::GroundWorld ground;
    std::vector<Person> people;
    engine::progress::WorldClock clock;
    engine::player::ItemTable items;
    engine::player::RecipeTable recipes;     // what a piece gives back when it comes down
    engine::Mining mining;
    double t = 0.0;                      // seconds of play since it started
    float at[2] = {0.0f, 0.0f};          // where the world is kept awake: the start

    bool open(uint64_t seed, std::string& err) {
        if (!items.load("game/data/items.json", err) || !recipes.load("game/data/recipes.json", items, err)) return false;
        if (!world.open(seed, err)) return false;
        clock.set_day_length(items.day_length_s);
        world.drops().set_tuning(items.drops);
        for (int i = 0; i < items.size(); ++i)
            world.drops().set_shape(items[i].id, engine::Drops::Shape(items[i].drop_shape));
        world.drops().set_ground([this](float x, float z, float y) { return world.ground_below(x, z, y); });
        const worldgen::SpawnPoint& s = world.ground().world().spawn;
        at[0] = s.x;
        at[1] = s.z;

        if (!physics.init(err) || !pieces.load("game/data/pieces.json", err)) return false;
        builds.init(&pieces, &physics);
        physics.set_column_height([this](float x, float z) { return world.ground().height(x, z); });
        world.drops().set_physics(&physics);
        sim.init_bodies(world, physics);
        sim.felling.set_tuning(items.logs);
        engine::RockMeshes rocks;
        if (!sim.props.build(world.ground().table(), "worldgen/data/archetypes.json", &rocks, err)) return false;
        if (!sim.load_table(world, "game/data/creatures.json", err) || !sim.init_nav(world, builds, 3, err) ||
            !sim.init_minds(physics, err)) return false;
        sim.minds.light() = items.stealth.light;
        sim.items = &items;
        sim.recipes = &recipes;
        sim.targets = [this] {
            std::vector<engine::mobs::Combat::Target> t;
            for (const Person& p : people) {
                engine::mobs::Combat::Target q;
                q.player = p.id;
                q.present = true;
                for (int k = 0; k < 3; ++k) q.feet[k] = p.feet[k];
                t.push_back(q);
            }
            return t;
        };
        ground.init(&world, &physics, &sim.props, rocks, 3);
        world.on_edit([this](const float lo[3], const float hi[3]) {
            ground.invalidate(lo, hi);
            sim.nav.invalidate_box(lo, hi);
        });
        people.assign(1, Person());
        stand(people[0], s.x, s.z);
        return true;
    }

    void stand(Person& p, float x, float z) {
        p.feet[0] = x;
        p.feet[2] = z;
        p.feet[1] = world.ground_below(x, z, world.ground().height(x, z) + 1.0f);
    }

    std::vector<std::array<float, 3> > round() const {
        std::vector<std::array<float, 3> > r;
        for (const Person& p : people) r.push_back({{p.feet[0], p.feet[1], p.feet[2]}});
        return r;
    }

    // What the pieces changed, told to the navmesh.
    void builds_changed() {
        std::vector<float> b;
        builds.take_changed(b);
        for (size_t i = 0; i + 5 < b.size(); i += 6) sim.nav.invalidate_box(&b[i], &b[i + 3]);
    }

    // The creatures' part of a step.
    void creatures() {
        engine::server::Simulation::Frame f;
        f.now = clock.seconds();
        f.round = f.bodies = round();
        for (const Person& p : people) {
            engine::mobs::Minds::Player m;
            m.id = p.id;
            m.present = true;
            for (int k = 0; k < 3; ++k) m.feet[k] = p.feet[k];
            m.level_db = p.level_db;
            m.visibility = p.visibility;
            m.lux = p.lux;
            f.players.push_back(m);
        }
        f.env.ground = [this](float x, float z, float& y) { return sim.ground(x, z, y); };
        f.env.biome_weight = [this](float x, float z, int b) { return sim.biome_weight(x, z, b); };
        f.env.slope = [this](float x, float z) { return sim.slope(x, z); };
        f.env.trees_within = [this](float x, float z, float r) { return sim.trees_within(x, z, r); };
        f.env.build_within = [this](float x, float z, float r) { return sim.build_within(x, z, r); };
        f.env.visible = [this](const float[3], const float head[3]) {
            for (const Person& p : people) if (sim.could_see(p.feet, p.yaw, head)) return true;
            return false;
        };
        sim.step(f, [this](float dt) {
            sim.fight(dt, [this](const engine::mobs::Combat::Blow& b) {
                for (Person& p : people) p.blows += p.id == b.player ? 1 : 0;
            });
        });
    }
    // The trees, rocks and navmesh round everybody, and the trunks among them to
    // walk into.
    std::vector<std::array<float, 2> > flat_round() const {
        std::vector<std::array<float, 2> > r;
        for (const Person& p : people) r.push_back({{p.feet[0], p.feet[2]}});
        return r;
    }
    void stream(bool wait) {
        const std::vector<std::array<float, 2> > r = flat_round();
        world.keep_round(r);
        world.stream_rocks(0.0f, 0.0f, 0.0f, wait);
        world.stream_trees(0.0f, 0.0f, 0.0f, false);
        if (wait) world.stream_trees(0.0f, 0.0f, 0.0f, true);
        world.stream_forage(at[0], at[1], wait);
        world.settle_on_ground(float(t), wait);
        sim.felling.stream(r);
    }

    // One file of a save: absent is fine (nothing of that kind happened), but
    // one that is there and will not load is an error.
    bool read(const std::string& path, std::string& err, const std::function<bool(std::string&)>& load) {
        if (!engine::saves::file_exists(path)) return true;
        std::string e;
        if (load(e)) return true;
        err = path + ": " + e;
        return false;
    }

    bool load(const std::string& dir, std::string& err) {
        const uint32_t fid = world.ground().field_id();
        bool mis = false;
        if (!read(dir + "/edits.bin", err, [&](std::string& e) {
                return world.load_edits((dir + "/edits.bin").c_str(), e, mis);
            })) return false;
        if (!read(dir + "/trees.bin", err, [&](std::string& e) {
                return sim.felling.load((dir + "/trees.bin").c_str(), fid, e, mis);
            })) return false;
        if (!read(dir + "/forage.bin", err, [&](std::string& e) {
                return world.forage().load((dir + "/forage.bin").c_str(), fid, e);
            })) return false;
        if (!read(dir + "/drops.bin", err, [&](std::string& e) {
                return world.drops().load((dir + "/drops.bin").c_str(), fid, e, mis);
            })) return false;
        if (!read(dir + "/mined.bin", err, [&](std::string& e) {
                return mining.load((dir + "/mined.bin").c_str(), fid, e, mis);
            })) return false;
        if (!read(dir + "/structures.bin", err, [&](std::string& e) {
                return builds.load((dir + "/structures.bin").c_str(), fid, e, mis);
            })) return false;
        if (!read(dir + "/mobs.bin", err, [&](std::string& e) {
                return sim.creatures.load((dir + "/mobs.bin").c_str(), e);
            })) return false;
        for (const auto& kv : mining.all()) world.rock_field().set_mined(kv.first, kv.second.left);
        world.rock_field().commit_drops();
        return true;
    }

    // Everything round the start, waited for.
    void settle() {
        stream(true);
        for (Person& p : people) stand(p, p.feet[0], p.feet[2]);
        ground.update(round(), true);
        builds.update(round());
        builds_changed();
        sim.stream_nav(flat_round());
        while (!sim.nav.settled()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            sim.stream_nav(flat_round());
        }
    }

    void step(double dt) {
        t += dt;
        clock.run(float(dt));
        world.set_game_time(clock.seconds());
        world.update_weather(t);
        world.finish_async_dig();
        stream(false);
        sim.step_fires(float(dt));
        builds_changed();
        const std::vector<std::array<float, 3> > r = round();
        ground.update(r);
        builds.update(r);
        sim.stream_nav(flat_round());
        engine::SeaParams sea;
        sea.on = true;
        sea.level = world.ground().params().sea_level;
        sea.state = world.sea_state();
        sea.sea = world.sea();
        sea.swash = world.swash();
        sea.time = float(t);
        physics.set_sea(sea);
        creatures();
        std::vector<engine::TreeFelling::Body> under;
        for (const Person& p : people) {
            engine::TreeFelling::Body b;
            b.player = p.id;
            for (int k = 0; k < 3; ++k) b.feet[k] = p.feet[k];
            under.push_back(b);
        }
        sim.felling.set_players(under);
        sim.step_bodies(float(dt), float(dt));
        // A tree on somebody is theirs to feel, as a blow is.
        for (const engine::TreeFelling::PlayerHit& h : sim.felling.player_hits())
            for (Person& p : people) p.trees += p.id == h.player ? 1 : 0;
        sim.felling.clear_player_hits();
    }

    void describe() {
        size_t lying = 0;
        for (const engine::Drops::Drop& d : world.drops().drops()) lying += d.gib ? 0 : 1;
        const engine::WeatherState& w = world.weather_state();
        std::printf("  day %d, %05.2f h; %s, wind %.1f m/s, rain %.2f\n", clock.day(), double(clock.hour()),
                    engine::Weather::sky_name(world.weather().sky_of(w.storm)), double(w.wind_speed),
                    double(world.rain_falling()));
        std::printf("  dug: %zu voxels in %zu bricks\n", world.edits().edited_voxels(), world.edits().brick_count());
        std::printf("  round the start (%.0f, %.0f): %zu trees standing (%zu felled in the world, %zu logs lying), %zu rocks "
                    "(%zu mined), %zu plants (%zu picked)\n",
                    double(at[0]), double(at[1]), world.tree_field().standing().size(), sim.felling.felled(), sim.felling.pieces(),
                    world.rock_field().rocks().size(), mining.all().size(), world.forage().plants().size(),
                    world.forage().picked_count());
        std::printf("  lying on the ground: %zu; built: %zu pieces, %zu cells of them solid\n", lying, builds.pieces().size(),
                    builds.bodies());
        std::printf("  creatures: %zu awake, %zu asleep in their zones; navmesh %zu tiles; ground %zu tiles, %zu trunks "
                    "and rocks to walk into\n",
                    sim.creatures.live().size(), sim.creatures.frozen_count(), sim.nav.stats().tiles, ground.stats().tiles,
                    ground.stats().rocks + sim.felling.colliders());
    }
};

// --- opening a save --------------------------------------------------------------

int run(const std::string& dir, double seconds) {
    std::string err;
    engine::saves::WorldMeta m;
    if (!engine::saves::read_world_meta(dir, m, err)) {
        std::fprintf(stderr, "%s is not a world: %s\n", dir.c_str(), err.c_str());
        return 1;
    }
    // Its edits are anchored to a base terrain another version does not make.
    if (m.field_id != engine::SeedGround::field_id_for(m.seed)) {
        std::fprintf(stderr, "%s was made by generator %d; this server is generator %d and cannot open it\n",
                     dir.c_str(), m.generator, worldgen::kGeneratorVersion);
        return 1;
    }
    std::unique_ptr<Server> s(new Server);
    const Clock::time_point t0 = Clock::now();
    if (!s->open(m.seed, err) || !s->load(dir, err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    if (m.has_clock) s->clock.set(m.clock);
    s->world.set_game_time(s->clock.seconds());
    s->settle();
    std::printf("%s: seed %llu, open in %.0f ms\n", m.name.c_str(), static_cast<unsigned long long>(m.seed),
                ms_since(t0));
    s->describe();
    std::printf("  not read yet:");
    for (const char* f : {"rafts.txt", "bushes.bin", "world_state.txt"})
        if (engine::saves::file_exists(dir + "/" + f)) std::printf(" %s", f);
    std::printf("\n");
    std::fflush(stdout);

    // Sixty steps a second by the clock on the wall. One that falls behind
    // drops the time rather than running to catch up for ever.
    std::vector<float> took;
    Clock::time_point next = Clock::now();
    const auto step = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(kStep));
    while (seconds <= 0.0 || s->t < seconds) {
        const Clock::time_point a = Clock::now();
        s->step(kStep);
        if (seconds > 0.0) took.push_back(float(ms_since(a)));
        next += step;
        if (Clock::now() > next + 15 * step) next = Clock::now();
        std::this_thread::sleep_until(next);
    }
    std::sort(took.begin(), took.end());
    if (!took.empty())
        std::printf("ran %.0f s: a step %.3f ms in the median, %.3f at worst\n", s->t,
                    double(took[took.size() / 2]), double(took.back()));
    s->describe();
    return 0;
}

// --- the self test -----------------------------------------------------------------

using worldgen::TreeInstance;

// The trunk nearest somebody, and whether physics has it: what a ray at it, from a
// metre off its bark, meets there (1 for a trunk).
const TreeInstance* nearest_trunk(const Server& s, const Person& p) {
    const TreeInstance* best = nullptr;
    float d = 35.0f;
    for (const TreeInstance& t : const_cast<Server&>(s).world.tree_field().standing()) {
        const float e = std::hypot(t.x - p.feet[0], t.z - p.feet[2]);
        if (e < d && t.height > 6.0f) { d = e; best = &t; }
    }
    return best;
}
int trunk_ahead(const Server& s, const TreeInstance& t) {
    const float from[3] = {t.x + 1.5f, t.y + 1.3f, t.z}, dir[3] = {-1.0f, 0.0f, 0.0f};
    int prop = 0;
    return s.physics.probe_ray(from, dir, 2.0f, prop) >= 0.0f ? prop : 0;
}

// The creatures, with somebody for them to find, on ground, trunks and walls that
// nothing but this program made.
void creatures_test(const std::function<void(bool, const char*)>& check) {
    using engine::mobs::Mob;
    char line[200];
    std::string err;
    // However the frames fall, the same steps in the same time.
    int n[4] = {0, 0, 0, 0};
    const double rate[4] = {24.0, 60.0, 144.0, 61.3};
    bool order = true;
    for (int i = 0; i < 4; ++i) {
        engine::server::FixedStep s;
        for (int f = 0; f < int(rate[i] * 10.0 + 0.5); ++f) {
            n[i] += s.take(1.0 / rate[i]);
            order = order && s.between() >= 0.0f && s.between() <= 1.0f;
        }
    }
    check(order && n[0] == 600 && n[1] == 600 && n[2] == 600 && n[3] == 600, "ten seconds is 600 steps at 24, 60, 61 and 144 frames a second");

    std::unique_ptr<Server> s(new Server);
    if (!s->open(0, err)) { check(false, err.c_str()); return; }
    s->clock.set(12.0 * 3600.0);
    s->world.set_game_time(s->clock.seconds());
    s->sim.table.spawns.clear();                  // only who is put there
    s->settle();
    Person& p = s->people[0];
    float worst = 0.0f;
    int missing = 0;
    for (int i = 0; i < 400; ++i) {
        const float x = p.feet[0] + float(i % 20 - 10) * 2.0f, z = p.feet[2] + float(i / 20 - 10) * 2.0f;
        const float h = s->world.ground_below(x, z, s->world.ground().height(x, z) + 1.0f);
        const float from[3] = {x, h + 0.4f, z}, down[3] = {0.0f, -1.0f, 0.0f};
        int prop = 0;
        const float d = s->physics.probe_ray(from, down, 3.0f, prop);
        if (prop) continue;                       // on a rock
        if (d < 0.0f) ++missing; else worst = (std::max)(worst, std::fabs(d - 0.4f));
    }
    std::snprintf(line, sizeof line, "there is ground to stand on for 20 m round them, within %.2f m of the field", double(worst));
    check(missing == 0 && worst < 0.4f, line);

    // Dug beside them, the ground that is collided with goes down too.
    {
        const float x = p.feet[0] + 5.0f, z = p.feet[2] + 5.0f, y = s->world.ground_below(x, z, p.feet[1] + 6.0f);
        const float at3[3] = {x, y + 1.0f, z}, down[3] = {0.0f, -1.0f, 0.0f};
        int prop = 0;
        const float was = s->physics.probe_ray(at3, down, 8.0f, prop);
        s->world.dig(x, y, z, 2.0f, -4.0f, 1);
        float now = was;
        int steps = 0;
        for (; steps < 300 && !(now > was + 1.5f); ++steps) {
            s->step(kStep);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            now = s->physics.probe_ray(at3, down, 8.0f, prop);
        }
        std::snprintf(line, sizeof line, "a dig two metres deep is fallen into (%.1f m down from %.1f, %d steps on)", double(now), double(was), steps);
        check(was > 0.0f && now > was + 1.5f, line);
    }

    // Somewhere a satyr can walk to them from, with nothing in the way.
    const int satyr = s->sim.table.find("satyr");
    float from[3] = {0, 0, 0};
    bool found = false;
    const unsigned short walk = engine::nav::kFlagWalk;
    for (int k = 0; k < 64 && !found; ++k) {
        const float a = float(k) * 0.0981748f * 5.0f, d = 12.0f + float(k % 3);
        const float q[3] = {p.feet[0] + d * std::sin(a), s->world.ground().height(p.feet[0] + d * std::sin(a), p.feet[2] + d * std::cos(a)),
                            p.feet[2] + d * std::cos(a)}, ext[3] = {1.0f, 3.0f, 1.0f};
        if (!s->sim.nav.nearest(q, ext, walk, from)) continue;
        const float e0[3] = {from[0], from[1] + 1.6f, from[2]}, e1[3] = {p.feet[0], p.feet[1] + 1.2f, p.feet[2]};
        found = s->sim.clear(e0, e1);
    }
    check(satyr >= 0 && found, "a place for a satyr in sight of them");
    if (satyr < 0 || !found) return;
    const float dx = p.feet[0] - from[0], dz = p.feet[2] - from[2], far_off = std::hypot(dx, dz);
    const uint32_t id = s->sim.creatures.spawn_at(satyr, from, std::atan2(dx, dz), s->clock.seconds());
    float t_blow = -1.0f, sunk = 0.0f;
    bool body = false;
    for (int i = 0; i < 900 && t_blow < 0.0f; ++i) {
        s->step(kStep);
        const Mob* m = s->sim.creatures.find_live(id);
        if (!m) break;
        const engine::mobs::Locomotion::Body* b = s->sim.loco.body(id);
        body = body || (b && b->walker);
        sunk = (std::max)(sunk, std::fabs(m->pos[1] - s->world.ground_below(m->pos[0], m->pos[2], m->pos[1] + 0.5f)));
        if (p.blows) t_blow = float(i) * float(kStep);
    }
    std::snprintf(line, sizeof line, "it sees them at %.0f m, comes, and its blow is reported (%.1f s)", double(far_off), double(t_blow));
    check(t_blow > 0.5f, line);
    std::snprintf(line, sizeof line, "it walked there with a body, on the ground (within %.2f m)", double(sunk));
    check(body && sunk < 0.45f, line);

    // A wall across its way: seen by physics, walked round by the navmesh.
    s->sim.creatures.remove(id);
    const int wall = s->pieces.find("wood_wall_2x2");
    const float yaw = std::atan2(dx, dz), mx = from[0] + 0.5f * dx, mz = from[2] + 0.5f * dz;
    const float rot[4] = {0.0f, std::sin(0.5f * yaw), 0.0f, std::cos(0.5f * yaw)};
    const float along[2] = {std::cos(yaw), -std::sin(yaw)};
    std::vector<uint32_t> up;
    for (int k = -2; k <= 2 && wall >= 0; ++k) {
        const float x = mx + along[0] * 2.0f * float(k), z = mz + along[1] * 2.0f * float(k);
        for (int h = 0; h < 2; ++h) {
            const float at3[3] = {x, s->world.ground().height(mx, mz) - 1.0f + 2.0f * float(h), z};
            up.push_back(s->builds.place(wall, at3, rot, s->clock.seconds(), true));
        }
    }
    std::vector<float> path;
    float before = 0.0f, after = 0.0f;
    bool whole = false;
    s->sim.nav.path(from, p.feet, walk, path, &before, &whole);
    s->step(kStep);
    s->settle();
    const float e0[3] = {from[0], from[1] + 1.0f, from[2]}, e1[3] = {p.feet[0], p.feet[1] + 1.0f, p.feet[2]};
    check(up.size() == 10 && !s->sim.clear(e0, e1), "a wall ten metres long stands between, and cannot be seen through");
    const bool way = s->sim.nav.path(from, p.feet, walk, path, &after, &whole);
    std::snprintf(line, sizeof line, "the way round it is longer: %.1f m from %.1f", double(after), double(before));
    check(way && whole && after > before + 1.0f, line);

    // Two friends four hundred metres apart, each with their own ground.
    Person two;
    two.id = 2;
    s->people.push_back(two);
    float best = 1e9f, bx = 0.0f, bz = 0.0f;
    for (int k = 0; k < 48; ++k) {
        const float a = float(k) * 0.1308997f, x = s->at[0] + 400.0f * std::sin(a), z = s->at[1] + 400.0f * std::cos(a);
        const float h = s->world.ground().height(x, z);
        if (h > 4.0f && h < best) { best = h; bx = x; bz = z; }
    }
    check(best < 1e8f, "dry land 400 m off for a second person");
    s->stand(s->people[1], bx, bz);
    s->settle();
    s->sim.creatures.spawn_at(satyr, s->people[1].feet, 0.0f, s->clock.seconds());
    s->sim.creatures.spawn_at(satyr, from, 0.0f, s->clock.seconds());
    for (int i = 0; i < 30; ++i) s->step(kStep);
    check(s->ground.has(s->at[0], s->at[1]) && s->ground.has(bx, bz) && s->sim.nav.has_tile(bx, bz) && s->sim.loco.near_count() == 2,
          "both have ground, a navmesh, and a creature with a body beside them");

    // ... and trunks to walk into, there as here: three hundred metres past where
    // the trees round the start end.
    {
        const TreeInstance* trunk[2] = {nearest_trunk(*s, s->people[0]), nearest_trunk(*s, s->people[1])};
        int prop[2] = {0, 0}, rocks = 0;
        for (int i = 0; i < 2; ++i) prop[i] = trunk[i] ? trunk_ahead(*s, *trunk[i]) : 0;
        for (const worldgen::RockInstance& r : s->world.rock_field().rocks())
            rocks += std::hypot(r.x - bx, r.z - bz) < 150.0f;
        std::snprintf(line, sizeof line, "a tree near each of them stops a ray (%d and %d), and %d rocks lie round the far one", prop[0], prop[1], rocks);
        check(prop[0] && prop[1] && rocks > 0, line);
    }

    // What lives and what is built, through files.
    const std::string dir = "build/server_test/";
    const uint32_t fid = s->world.ground().field_id();
    bool mis = false;
    const bool saved = s->sim.creatures.save((dir + "mobs.bin").c_str(), err) && s->builds.save((dir + "structures.bin").c_str(), fid, err);
    const size_t lived = s->sim.creatures.live().size() + s->sim.creatures.frozen_count();
    s->builds.clear();
    s->sim.creatures.clear();
    const bool back = saved && s->sim.creatures.load((dir + "mobs.bin").c_str(), err) &&
                      s->builds.load((dir + "structures.bin").c_str(), fid, err, mis);
    s->step(kStep);
    check(back && lived == 2 && s->sim.creatures.live().size() + s->sim.creatures.frozen_count() == lived &&
              s->builds.pieces().size() == up.size(),
          back ? "both and the wall come back from a save" : err.c_str());
    std::remove((dir + "mobs.bin").c_str());
    std::remove((dir + "structures.bin").c_str());
}

// One with room to come down, the way it leans, on ground that is collided with.
// The nearest, or the thickest for 150 m round.
bool tree_with_room(Server& s, TreeInstance& out, float lean[3], float& tall, float& trunk, bool thick = false) {
    const std::vector<TreeInstance> st = s.world.tree_field().standing();
    bool found = false;
    float best = 28.0f;
    for (const TreeInstance& c : st) {
        float base[3], h = 0.0f, r = 0.0f, q[4];
        int hits = 0;
        const float d = std::hypot(c.x - s.at[0], c.z - s.at[1]);
        if (d > (thick ? 150.0f : best) || d < 4.0f || !s.sim.felling.tree_info(c.id, base, h, r, hits) || h < 8.0f || h > (thick ? 30.0f : 18.0f) || r < 0.1f) continue;
        engine::tree_standing_rotation(c, q);
        const float ux = 2.0f * (q[0] * q[1] - q[3] * q[2]), uz = 2.0f * (q[1] * q[2] + q[3] * q[0]), l = std::hypot(ux, uz);
        if (l < 0.01f) continue;
        bool room = true;
        for (const TreeInstance& o : st) {
            const float ex = o.x - c.x, ez = o.z - c.z, along = (ex * ux + ez * uz) / l;
            room = room && (o.id == c.id || along < -1.0f || along > h + 2.0f || std::fabs(ez * ux - ex * uz) / l > 2.5f);
        }
        if (!room || (thick && r <= trunk)) continue;
        found = true;
        out = c;
        best = d;
        tall = h;
        trunk = r;
        lean[0] = ux / l;
        lean[2] = uz / l;
    }
    return found;
}

// A tree cut down with nobody to see it: it falls, comes to rest, and lies there in
// another server that opens the save.
void felling_test(const std::function<void(bool, const char*)>& check) {
    using engine::TreeFelling;
    char line[240];
    std::string err;
    std::unique_ptr<Server> s(new Server);
    if (!s->open(0, err)) { check(false, err.c_str()); return; }
    s->sim.table.spawns.clear();
    s->settle();
    float lean[3] = {0, 0, 0}, tall = 0.0f, trunk = 0.0f;
    TreeInstance tree;
    const bool room = tree_with_room(*s, tree, lean, tall, trunk);
    check(room, "a tree near the start with room to fall");
    if (!room) return;
    TreeFelling& F = s->sim.felling;
    check(trunk_ahead(*s, tree) != 0, "its trunk stands in the way");
    // An axe's blows, from beside it.
    const float eye[3] = {tree.x - lean[2] * 1.5f, tree.y + 1.4f, tree.z + lean[0] * 1.5f}, at_it[3] = {lean[2], 0.0f, -lean[0]};
    int blows = 0, r = TreeFelling::kChopNothing;
    while (blows < 40 && r != TreeFelling::kChopFelled) { r = F.chop(eye, at_it, float(s->t), F.tuning().chop_damage); ++blows; }
    std::snprintf(line, sizeof line, "%d blows of an axe bring a %.0f m one down", blows, double(tall));
    check(r == TreeFelling::kChopFelled && s->world.tree_field().is_felled(tree.id), line);
    float pos[3], rot[4], rested = -1.0f, shed = -1.0f;
    bool active = true;
    for (int i = 0; i < 60 * 20 && rested < 0.0f; ++i) {
        s->step(kStep);
        if (shed < 0.0f && F.debris() > 0) shed = float(i + 1) * float(kStep);
        if (F.log_pose(tree.id, pos, rot, active) && !active && shed >= 0.0f) rested = float(i + 1) * float(kStep);
    }
    auto log_of = [&](Server& w, TreeFelling::Shape& out) {
        std::vector<TreeFelling::Shape> sh;
        w.sim.felling.shapes(sh);
        for (const TreeFelling::Shape& f : sh) if (f.capsule && f.tree == tree.id) { out = f; return true; }
        return false;
    };
    TreeFelling::Shape lay;
    const bool have = log_of(*s, lay);
    // Both ends of it, over the ground the world says is there.
    float over[2] = {99.0f, 99.0f};
    for (int e = 0; e < 2 && have; ++e) {
        const float* p = e ? lay.b : lay.a;
        over[e] = p[1] - s->world.ground_below(p[0], p[2], p[1] + 1.0f);
    }
    const float flat = have ? std::fabs(lay.b[1] - lay.a[1]) / std::hypot(lay.b[0] - lay.a[0], lay.b[2] - lay.a[2]) : 9.0f;
    std::snprintf(line, sizeof line, "it falls, its crown off at %.1f s, and lies still at %.1f s, its ends %.2f and %.2f m over the ground", double(shed),
                  double(rested), double(over[0]), double(over[1]));
    check(shed > 0.5f && rested > shed && have && flat < 0.7f && over[0] > -0.1f && over[1] > -0.1f && (std::min)(over[0], over[1]) < trunk + 0.4f, line);
    // The navmesh hears of it: made again there, with the log in it.
    s->settle();
    {
        const float mid[3] = {0.5f * (lay.a[0] + lay.b[0]), 0.5f * (lay.a[1] + lay.b[1]) - lay.r, 0.5f * (lay.a[2] + lay.b[2])}, ext[3] = {0.1f, 0.6f, 0.1f};
        float on[3];
        const bool there = s->sim.nav.nearest(mid, ext, engine::nav::kFlagWalk, on) && std::hypot(on[0] - mid[0], on[2] - mid[2]) < 0.05f && on[1] < mid[1] + 0.2f;
        check(!there, "nobody can walk through where it lies");
    }

    const std::string dir = "build/server_test";
    const uint32_t fid = s->world.ground().field_id();
    const bool saved = F.save((dir + "/trees.bin").c_str(), fid, err);
    std::unique_ptr<Server> b(new Server);
    const bool opened = saved && b->open(0, err) && b->sim.felling.load((dir + "/trees.bin").c_str(), fid, err, active);
    check(opened, opened ? "the save opens in another server" : err.c_str());
    if (opened) {
        b->sim.table.spawns.clear();
        b->settle();
        for (int i = 0; i < 120; ++i) b->step(kStep);
        TreeFelling::Shape again;
        const bool got = log_of(*b, again);
        const float moved = got ? std::hypot(std::hypot(again.a[0] - lay.a[0], again.a[1] - lay.a[1]), again.a[2] - lay.a[2]) : 99.0f;
        std::snprintf(line, sizeof line, "the log is where it lay two seconds on (%.3f m), and the tree is not standing", double(moved));
        check(got && moved < 0.02f && b->world.tree_field().is_felled(tree.id) && b->sim.felling.felled() == s->sim.felling.felled(), line);
    }
    std::remove((dir + "/trees.bin").c_str());
}

// WHAT A HIT DOES with nobody to see it: health, death and loot, fires, walls and
// wood, all of it by the simulation alone.
void hits_test(const std::function<void(bool, const char*)>& check) {
    using engine::mobs::Mob;
    char line[320];
    std::string err;
    std::unique_ptr<Server> s(new Server);
    if (!s->open(0, err)) { check(false, err.c_str()); return; }
    s->clock.set(12.0 * 3600.0);
    s->world.set_game_time(s->clock.seconds());
    s->world.set_rain(0.0f);
    s->sim.table.spawns.clear();
    s->settle();
    engine::server::Simulation& S = s->sim;
    Person& p = s->people[0];
    // Everything lying about, by item; and what one creature is to leave.
    using Bag = std::map<std::string, int>;
    auto lying = [&] {
        Bag b;
        for (const engine::Drops::Drop& d : s->world.drops().drops()) if (!d.gib && !d.going) b[d.item] += d.count;
        return b;
    };
    auto loot_of = [&](const Mob& m) {
        Bag b;
        for (const std::pair<size_t, int>& r : S.roll_loot(m)) b[S.table.kinds[size_t(m.kind)].drops[r.first].item] += r.second;
        return b;
    };
    auto said = [](const Bag& b) {
        std::string t;
        for (const auto& kv : b) t += (t.empty() ? "" : ", ") + std::to_string(kv.second) + " " + kv.first;
        return t.empty() ? std::string("nothing") : t;
    };
    auto put = [&](const char* kind, float dx, float dz, float health) {
        const float x = p.feet[0] + dx, z = p.feet[2] + dz;
        const float at[3] = {x, s->world.ground_below(x, z, p.feet[1] + 6.0f), z};
        const uint32_t id = S.creatures.spawn_at(S.table.find(kind), at, 0.0f, s->clock.seconds());
        S.creatures.find_live(id)->health = health;
        return id;
    };
    // The farthest any of it lies from a point.
    auto spread = [&](const float at[3]) {
        float far_off = 0.0f;
        for (const engine::Drops::Drop& d : s->world.drops().drops()) far_off = (std::max)(far_off, std::hypot(d.pos[0] - at[0], d.pos[2] - at[2]));
        return far_off;
    };

    // Bled and burned to death: a while of it, then its loot where it fell.
    for (int c = 0; c < engine::kConditions; ++c) {
        s->world.drops().clear();
        const uint32_t id = put("amalthea", 9.0f, 0.0f, 5.0f);
        const Bag want = loot_of(*S.creatures.find_live(id));
        const uint64_t n0 = S.tally.by_conditions;
        float builds[engine::kConditions] = {0, 0}, was[3] = {0, 0, 0}, t = 0.0f;
        builds[c] = 1000.0f;
        S.afflict(*S.creatures.find_live(id), builds, 1.0f, 0);
        for (; t < 12.0f; t += float(kStep)) {
            const Mob* m = S.creatures.find_live(id);
            if (!m) break;
            for (int k = 0; k < 3; ++k) was[k] = m->pos[k];
            s->step(kStep);
        }
        const bool dead = !S.creatures.find_live(id);
        for (int i = 0; i < 180; ++i) s->step(kStep);
        const Bag got = lying();
        const float off = spread(was);
        std::snprintf(line, sizeof line, "an amalthea that %ss is dead of it in %.1f s, and %s lies within %.1f m (%s due)",
                      engine::condition_name(c), double(t), said(got).c_str(), double(off), said(want).c_str());
        check(dead && t > 0.5f && !want.empty() && got == want && off < 5.0f && S.tally.by_conditions == n0 + 1 && S.afflicted.empty(), line);
    }
    // One kills another. What the goat makes of the sheep is its own affair, so it
    // is asked for the blow and they are held in reach of it.
    {
        s->world.drops().clear();
        const uint32_t goat = put("goat", 9.0f, 0.0f, 60.0f), sheep = put("amalthea", 9.0f, 1.2f, 1.0f);
        const Bag want = loot_of(*S.creatures.find_live(sheep));
        const uint64_t n0 = S.tally.by_creatures;
        float at[3] = {0, 0, 0};
        for (int k = 0; k < 3; ++k) at[k] = S.creatures.find_live(sheep)->pos[k];
        const Mob stood = *S.creatures.find_live(goat);
        int i = 0;
        for (; i < 300 && S.creatures.find_live(sheep); ++i) {
            Mob* a = S.creatures.find_live(goat);
            Mob* v = S.creatures.find_live(sheep);
            for (int k = 0; k < 3; ++k) { a->pos[k] = stood.pos[k]; v->pos[k] = at[k]; }
            a->yaw = 0.0f;
            if (!S.combat.busy(goat)) S.combat.begin(*a, sheep);
            s->step(kStep);
        }
        const bool dead = !S.creatures.find_live(sheep), alive = S.creatures.find_live(goat) != nullptr;
        S.creatures.remove(goat);
        for (int k = 0; k < 180; ++k) s->step(kStep);
        const Bag got = lying();
        std::snprintf(line, sizeof line, "a goat kills an amalthea with a blow (%.1f s), and %s lies there (%s due)", double(float(i) * float(kStep)),
                      said(got).c_str(), said(want).c_str());
        check(dead && alive && !want.empty() && got == want && spread(at) < 5.0f && S.tally.by_creatures == n0 + 1, line);
        s->world.drops().clear();
    }
    // A player's blow, as their machine would report it: hurt, then dead.
    {
        const uint32_t id = put("goat", 9.0f, 0.0f, 30.0f);
        engine::server::Simulation::Strike b;
        b.id = id;
        b.damage = 28.0f;
        const auto one = S.strike(b);
        const Mob* m = S.creatures.find_live(id);
        const float left = m ? m->health : -1.0f;
        const auto two = S.strike(b), three = S.strike(b);
        check(one.landed && !one.died && std::fabs(left - (30.0f - 28.0f * one.through)) < 0.01f && two.died && !three.landed && !S.creatures.find_live(id),
              "a player's blow hurts, the next kills, and a third finds nobody");
        s->world.drops().clear();
    }

    const int wall = s->pieces.find("wood_wall_2x2"), fire = s->pieces.find("campfire"), spit = s->pieces.find("cooking_station");
    auto cost = [&](int type) {
        Bag b;
        const int r = S.recipe_of(type);
        if (r >= 0) for (const engine::player::Ingredient& i : s->recipes[r].cost) b[i.item] += i.count;
        return b;
    };
    // A blow meant for somebody behind a wall.
    {
        const uint32_t satyr = put("satyr", 2.0f, 0.0f, 1000.0f);
        const float yaw = 1.5707963f, rot[4] = {0.0f, std::sin(0.5f * yaw), 0.0f, std::cos(0.5f * yaw)};
        const float at[3] = {p.feet[0] + 1.0f, p.feet[1] - 0.2f, p.feet[2]};
        const uint32_t w = s->builds.place(wall, at, rot, s->clock.seconds(), true);
        const float whole = s->builds.find(w)->health;
        const Mob stood = *S.creatures.find_live(satyr);
        const int blows = p.blows;
        float after = whole;
        int i = 0;
        for (; i < 900 && s->builds.find(w); ++i) {
            Mob* m = S.creatures.find_live(satyr);
            for (int k = 0; k < 3; ++k) m->pos[k] = stood.pos[k];
            m->yaw = -1.5707963f;
            if (!S.combat.busy(satyr)) S.combat.begin(*m, 0, p.id);
            s->step(kStep);
            const engine::build::Placed* q = s->builds.find(w);
            if (q && q->health < after && after == whole) {
                after = q->health;
                s->builds.damage(w, after - 1.0f);        // the next one finishes it
            }
        }
        S.creatures.remove(satyr);
        const Bag got = lying(), want = cost(wall);
        std::snprintf(line, sizeof line, "a satyr's blows at them meet the wall between: %.0f of its %.0f, then down, leaving %s (%s due); %d reach them",
                      double(whole - after), double(whole), said(got).c_str(), said(want).c_str(), p.blows - blows);
        check(!s->builds.find(w) && after < whole && !want.empty() && got == want && p.blows == blows, line);
        s->world.drops().clear();
    }
    // A tree on a wall, and what is left of the tree made firewood.
    {
        float lean[3] = {0, 0, 0}, tall = 0.0f, trunk = 0.0f;
        TreeInstance tree;
        const bool room = tree_with_room(*s, tree, lean, tall, trunk, true);
        check(room && trunk > 0.2f, "a stout tree with room to fall");
        if (room) {
            // One worth a blow is not beside the start: somebody goes and stands by it.
            s->stand(p, tree.x - lean[2] * 12.0f, tree.z + lean[0] * 12.0f);
            s->settle();
            // Three worn walls in its way: which of them stops it is the fall's to say.
            const float yaw = std::atan2(lean[0], lean[2]), rot[4] = {0.0f, std::sin(0.5f * yaw), 0.0f, std::cos(0.5f * yaw)};
            uint32_t w[3];
            float whole = 0.0f;
            for (int k = 0; k < 3; ++k) {
                const float d = (0.3f + 0.15f * float(k)) * tall, x = tree.x + lean[0] * d, z = tree.z + lean[2] * d;
                const float at[3] = {x, s->world.ground_below(x, z, tree.y + 5.0f), z};
                w[k] = s->builds.place(wall, at, rot, s->clock.seconds(), true);
                whole = s->builds.find(w[k])->health;
                s->builds.damage(w[k], whole - 15.0f);
            }
            // Another well out of its way, to be left alone.
            const float ax = tree.x + lean[2] * 14.0f, az = tree.z - lean[0] * 14.0f, aside[3] = {ax, s->world.ground_below(ax, az, tree.y + 8.0f), az};
            const uint32_t w2 = s->builds.place(wall, aside, rot, s->clock.seconds(), true);
            S.felling.fell_toward(tree.id, lean, false);
            for (int i = 0; i < 360; ++i) s->step(kStep);
            Bag want;
            int down = 0;
            std::string took;
            for (int k = 0; k < 3; ++k) {
                const engine::build::Placed* q = s->builds.find(w[k]);
                char one[40];
                std::snprintf(one, sizeof one, q ? "%s%.1f left" : "%sdown", k ? ", " : "", q ? double(q->health) : 0.0);
                took += one;
                if (q) { s->builds.remove(w[k]); continue; }
                ++down;
                for (const auto& kv : cost(wall)) want[kv.first] += kv.second;
            }
            const Bag got = lying();
            const engine::build::Placed* q2 = s->builds.find(w2);
            std::snprintf(line, sizeof line, "a %.0f m tree comes down on three worn walls (%s), leaving %s (%s due); one beside it stands whole", double(tall),
                          took.c_str(), said(got).c_str(), said(want).c_str());
            check(down > 0 && got == want && q2 && q2->health == whole, line);
            s->builds.remove(w2);
            for (int i = 0; i < 600; ++i) s->step(kStep);
            s->world.drops().clear();
            // Chopped from above wherever it lies, until none of it is left to chop.
            int blows = 0, bundles = 0;
            for (; blows < 200 && !bundles; ++blows) {
                std::vector<engine::TreeFelling::Shape> sh;
                S.felling.shapes(sh);
                for (const engine::TreeFelling::Shape& l : sh) {
                    if (!l.capsule || l.tree != tree.id) continue;
                    const float eye[3] = {0.5f * (l.a[0] + l.b[0]), 0.5f * (l.a[1] + l.b[1]) + 1.2f, 0.5f * (l.a[2] + l.b[2])}, down[3] = {0.0f, -1.0f, 0.0f};
                    S.felling.chop(eye, down, float(s->t), S.felling.tuning().chop_damage);
                    break;
                }
                s->step(kStep);
                bundles = lying()[S.felling.tuning().wood_item];
            }
            std::snprintf(line, sizeof line, "its log, chopped up, leaves wood lying (%d blows, %d wood)", blows, bundles);
            check(bundles > 0, line);
            s->world.drops().clear();
        }
    }
    // Fires: meat over one, one rained on and one under a roof, and one left to burn.
    {
        const double day = engine::build::Structures::kFuelDay;
        const float rot[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        float at[3] = {p.feet[0] + 6.0f, 0.0f, p.feet[2]};
        at[1] = s->world.ground_below(at[0], at[2], p.feet[1] + 6.0f);
        const uint32_t open = s->builds.place(fire, at, rot, s->clock.seconds(), true);
        const uint32_t bar = s->builds.place(spit, at, rot, s->clock.seconds(), true);
        const auto& rule = s->pieces[spit].cook[0];
        s->builds.cook_put(bar, rule.raw);
        const int secs = int(rule.cook_s) + 1;
        for (int i = 0; i < (secs - 2) * 60; ++i) s->step(kStep);
        const int early = s->builds.cook_stage(*s->builds.find(bar), 0);
        for (int i = 0; i < 120; ++i) s->step(kStep);
        std::snprintf(line, sizeof line, "meat over a fire is raw at %d s and roast at %d", secs - 2, secs);
        check(early == 0 && s->builds.cook_stage(*s->builds.find(bar), 0) == 1, line);
        // Down comes the spit: what was on it as well as what it cost.
        const bool down = S.take_blow(bar, 1.0e6f);
        Bag want = cost(spit);
        ++want[rule.cooked];
        check(down && lying() == want, ("the spit knocked down leaves " + said(lying())).c_str());
        s->world.drops().clear();

        float cover_at[3] = {at[0], 0.0f, at[2] + 9.0f};
        cover_at[1] = s->world.ground_below(cover_at[0], cover_at[2], p.feet[1] + 6.0f);
        const uint32_t dry = s->builds.place(fire, cover_at, rot, s->clock.seconds(), true);
        const int deck = s->pieces.find("wood_floor_2x2");
        const float turned[4] = {0.0f, 0.70710678f, 0.0f, 0.70710678f};
        for (int k = 0; k < 4; ++k)
            for (int h = -1; h <= 1; h += 2) {
                const float off = (k & 1) ? -2.0f : 2.0f;
                const float q[3] = {cover_at[0] + (k < 2 ? off : float(h)), cover_at[1], cover_at[2] + (k < 2 ? float(h) : off)};
                s->builds.place(wall, q, k < 2 ? turned : rot, s->clock.seconds(), true);
            }
        for (int k = 0; k < 4; ++k) {
            const float q[3] = {cover_at[0] + ((k & 1) ? 1.0f : -1.0f), cover_at[1] + 2.0f, cover_at[2] + ((k & 2) ? 1.0f : -1.0f)};
            s->builds.place(deck, q, rot, s->clock.seconds());
        }
        s->world.set_rain(1.0f);
        float t = 0.0f;
        const float need = s->pieces.cover().douse_s;
        for (; t < 2.0f * need && !s->builds.find(open)->out; t += float(kStep)) s->step(kStep);
        for (int i = 0; i < 300; ++i) s->step(kStep);
        const engine::build::Placed* q = s->builds.find(open);
        std::snprintf(line, sizeof line, "full rain puts out the fire in the open in %.1f s (%.0f), its wood still in it; the one in a hut burns on",
                      double(t), double(need));
        check(q->out && q->doused && std::fabs(t - need) < 0.2f && s->builds.fuel_left(open, s->clock.seconds() + 9.0 * day) > 3.5f &&
                  !s->builds.find(dry)->out, line);
        s->world.set_rain(0.0f);
        const double lasts = double(s->builds.fuel_left(dry, s->clock.seconds())) / double(s->pieces[fire].fuel_per_day) * day;
        const double began = s->clock.seconds();
        s->clock.set(began + lasts - 0.1 * day);
        s->step(kStep);
        const bool before = s->builds.find(dry)->out;
        s->clock.set(began + lasts + 0.1 * day);
        s->step(kStep);
        std::snprintf(line, sizeof line, "that one burns %.1f days on its wood, and is out", lasts / day);
        check(!before && s->builds.find(dry)->out, line);
        // A fire knocked down gives back its stones and what wood is unburnt.
        s->world.drops().clear();
        S.take_blow(dry, 1.0e6f);
        Bag stones = cost(fire);
        stones.erase(s->pieces[fire].fuel_item);
        check(lying() == stones, ("burnt out and knocked down it gives back " + said(lying()) + ", none of the wood").c_str());
    }
}

void world_test(const std::function<void(bool, const char*)>& check) {
    const std::string dir = "build/server_test";
    std::string err;
    std::unique_ptr<Server> a(new Server);
    if (!a->open(0, err)) { check(false, err.c_str()); return; }
    a->settle();
    const uint32_t fid = a->world.ground().field_id();
    check(!a->world.tree_field().standing().empty(), "trees stand round the start");
    check(!a->world.rock_field().rocks().empty(), "rocks lie round it");
    check(!a->world.forage().plants().empty(), "there are plants to pick");

    // A dig under a tree: told of, the ground lower, and the tree on it.
    int told = 0;
    a->world.on_edit([&](const float*, const float*) { ++told; });
    // The one of the lowest id: the list's order is a hash map's, which is not
    // the same on every system.
    worldgen::TreeInstance tree = a->world.tree_field().standing().front();
    for (const worldgen::TreeInstance& t : a->world.tree_field().standing())
        if (t.id < tree.id) tree = t;
    check(a->world.dig(tree.x, tree.y, tree.z, 3.0f, -4.0f, 1) && told == 1, "a dig is written and told of once");
    const float floor_a = a->world.ground_below(tree.x, tree.z, tree.y);
    check(floor_a < tree.y - 2.0f, "the ground under it is metres lower");
    auto base_of = [&](Server& s) {
        for (const worldgen::TreeInstance& t : s.world.tree_field().standing())
            if (t.id == tree.id) return t.y;
        return 1.0e9f;
    };
    for (int i = 0; i < 180; ++i) a->step(kStep);
    check(std::fabs(base_of(*a) - floor_a) < 0.01f, "the tree over it came down onto the new ground");

    // A plant picked, something put down, a crater planned on a worker.
    worldgen::ForageInstance plant = {};
    int given = 0;
    for (const worldgen::ForageInstance& f : a->world.forage().plants())
        if (!a->world.forage().struck_kind(f.species) && (plant.id == 0 || f.id < plant.id)) plant = f;
    given = a->world.forage().pick(plant.id, a->clock.seconds());
    check(given > 0 && !a->world.forage().ripe(plant.id, a->clock.seconds()), "a plant is picked");
    const float put[3] = {tree.x + 12.0f, a->world.ground().height(tree.x + 12.0f, tree.z) + 3.0f, tree.z};
    const float under = a->world.ground_below(put[0], put[2], put[1]);
    a->world.drops().add(a->items.logs.wood_item, 5, put, a->clock.seconds());
    check(a->world.drops().drops().size() == 1 && std::fabs(a->world.drops().drops()[0].pos[1] - under) < 0.01f && under < put[1],
          "a bundle is set down on the ground");
    const uint64_t serial = a->world.dig_serial();
    check(a->world.dig_async(tree.x + 30.0f, tree.y, tree.z, 8.0f, -4.0f, 1), "a crater is planned on a worker");
    for (int i = 0; i < 600 && a->world.dig_serial() == serial; ++i) {
        a->step(kStep);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    check(a->world.dig_serial() == serial + 1 && told == 2, "it lands");

    // Out to files and into another world of the same seed.
    engine::saves::WorldMeta m;
    m.name = "server_test";
    m.generator = worldgen::kGeneratorVersion;
    m.field_id = fid;
    m.clock = a->clock.seconds();
    m.has_clock = true;
    const bool saved = engine::saves::write_world_meta(dir, m, err) &&
                       a->world.save_edits((dir + "/edits.bin").c_str(), err) &&
                       a->world.forage().save((dir + "/forage.bin").c_str(), fid, err) &&
                       a->world.drops().save((dir + "/drops.bin").c_str(), fid, err);
    check(saved, saved ? "it saves" : err.c_str());
    std::unique_ptr<Server> b(new Server);
    const bool opened = b->open(0, err) && b->load(dir, err);
    check(opened, opened ? "a second world opens the save" : err.c_str());
    if (opened) {
        b->clock.set(m.clock);
        b->settle();
        check(b->world.edits().edited_voxels() == a->world.edits().edited_voxels(), "with every voxel dug");
        check(b->world.ground_below(tree.x, tree.z, tree.y) == floor_a, "the same ground under the tree, bit for bit");
        check(std::fabs(base_of(*b) - floor_a) < 0.01f, "the tree standing on it");
        check(!b->world.forage().ripe(plant.id, m.clock), "the plant still picked");
        check(b->world.drops().drops().size() == 1 && b->world.drops().drops()[0].count == 5, "and the bundle there");
        a->world.update_weather(5000.0);
        b->world.update_weather(5000.0);
        const engine::WeatherState &wa = a->world.weather_state(), &wb = b->world.weather_state();
        check(wa.storm == wb.storm && wa.wind_speed == wb.wind_speed && wa.rain == wb.rain,
              "both have the same weather at the same moment");
    }
    // Another seed's save is refused.
    std::unique_ptr<Server> c(new Server);
    if (c->open(1, err)) check(!c->load(dir, err), "a world of another seed refuses it");
    else check(false, err.c_str());
}

int self_test(const std::string& only) {
    int fails = 0;
    const std::function<void(bool, const char*)> check = [&](bool ok, const char* what) {
        std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
        std::fflush(stdout);
        fails += ok ? 0 : 1;
    };
    std::printf("server --self-test: seed 0, generator %d\n", worldgen::kGeneratorVersion);
    if (!engine::saves::make_dirs("build/server_test")) { std::printf("  FAIL  cannot make build/server_test\n"); return 1; }
    const struct { const char* name; void (*run)(const std::function<void(bool, const char*)>&); } parts[] = {
        {"world", world_test}, {"creatures", creatures_test}, {"felling", felling_test}, {"hits", hits_test}};
    bool any = false;
    for (const auto& p : parts) {
        if (!only.empty() && only != p.name) continue;
        any = true;
        p.run(check);
    }
    if (!any) { std::printf("  FAIL  no part called %s\n", only.c_str()); return 1; }
    std::printf("%d failures\n", fails);
    return fails;
}

}  // namespace

int main(int argc, char** argv) {
    std::string dir;
    double seconds = 0.0;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--self-test") return self_test(i + 1 < argc ? argv[i + 1] : "");
        if (a == "--seconds" && i + 1 < argc) seconds = std::atof(argv[++i]);
        else if (a[0] != '-' && dir.empty()) dir = a;
        else { std::fprintf(stderr, "what is %s?\n", a.c_str()); return 2; }
    }
    if (dir.empty()) {
        std::fprintf(stderr, "server <world folder> [--seconds <n>]\nserver --self-test [part]\n");
        return 2;
    }
    return run(dir, seconds);
}
