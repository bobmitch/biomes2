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
//                                           part alone: world, creatures, felling,
//                                           hits, messages, changes, moving, picture or
//                                           bandwidth
//                                           (they can run side by side)
//   server <world folder> --join            open it, and have somebody join: what
//                                           they are sent, and that it is that world
//
// It NEVER WRITES a save it opened. Nobody can join it yet but in this program: one person stands at
// the start so there is somewhere for the world to be awake, and a blow that
// lands on them is only counted (the one it lands on is to judge it, on their
// own machine). It names the files of the save it does not read. Run it from the repository root, as the engine is.
// ---------------------------------------------------------------------------
#include "engine/build/structures.h"
#include "engine/physics/physics_world.h"
#include "engine/player/items.h"
#include "engine/player/recipes.h"
#include "engine/progress/dialogue.h"
#include "engine/progress/progression.h"
#include "engine/progress/site_meanings.h"
#include "engine/progress/world_clock.h"
#include "engine/server/story.h"
#include "engine/rocks/mining.h"
#include "engine/save/saves.h"
#include "engine/server/dedicated.h"
#include "engine/server/feed.h"
#include "engine/server/ground_tile.h"
#include "engine/server/ground_world.h"
#include "engine/server/helm.h"
#include "engine/server/logs.h"
#include "engine/server/link.h"
#include "engine/server/mirror.h"
#include "engine/server/party.h"
#include "engine/server/onlook.h"
#include "engine/server/picture.h"
#include "engine/server/simulation.h"
#include "engine/server/watch.h"
#include "engine/world/game_world.h"
#include "engine/world/prop_shapes.h"
#include "tools/server/caller.h"
#include "worldgen/generator_version.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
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
// the renderer's draw distances: GameWorld::kPeopleReach round everybody.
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
    std::map<int, int> bag;      // what they carry, item and count: theirs to keep (decision 8)
    int room = 1 << 20;          // ... and what more of anything fits
    bool elsewhere = false;      // their machine moves them, and says where they are
    bool judges = false;         // ... and what a blow at them met
    float speed = 0.0f;
    engine::server::PersonState look;                        // what they are drawn from,
    engine::server::Act act = engine::server::Act::None;     // ... and what they are at
    float act_t = 0.0f, stagger = 0.0f, pitch = 0.0f;
    int   with = -1;
    bool  crouched = false, swimming = false, grounded = true;
    uint32_t on = 0;                                         // a vessel, and where on her
    float on_at[3] = {0.0f, 0.0f, 0.0f}, on_yaw = 0.0f;
};
// The sea and the ground a vessel is stepped by, with nobody's eyes on them.
void vessel_world(engine::build::Rafts& R, const GameWorld& w, const engine::build::PieceTable& t, int me, bool copy) {
    const float sea = w.ground().params().sea_level;
    R.init(&t);
    R.set_me(me, copy);
    engine::build::Rafts::set_wind_range(0.5f, 24.0f);
    R.set_world([sea](float x, float z) { return sea + 0.15f * std::sin(0.4f * x) * std::cos(0.3f * z); }, [](float, float, float out[2]) { out[0] = 6.0f; out[1] = 0.0f; },
                [&w](float x, float y, float z) { return w.edited_density(x, y, z) > 0.0f; }, [&w](float x, float z, float y) { return w.ground_below(x, z, y); });
}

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
    engine::server::Host host;               // what the people in it ask for (decision 6)
    engine::server::Link link;
    engine::server::Feed feed;               // ... and what they are told (decision 5)
    engine::server::Looks looks;
    engine::build::Rafts vessels;
    engine::server::Helm helm;
    engine::server::LentLogs lent;
    double t = 0.0;                      // seconds of play since it started
    float felled_on = 0.0f;              // what falling wood has done to those who judge for themselves
    float at[2] = {0.0f, 0.0f};          // where the world is kept awake: the start
    uint64_t seed = 0;

    bool open(uint64_t seed, std::string& err) {
        if (!items.load("game/data/items.json", err) || !recipes.load("game/data/recipes.json", items, err)) return false;
        if (!world.open(seed, err)) return false;
        this->seed = seed;
        clock.set_day_length(items.day_length_s);
        world.drops().set_tuning(items.drops);
        engine::server::drop_kinds(items, world.drops());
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
                q.judges = p.judges;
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
        host.init(world, sim, builds, mining);
        vessel_world(vessels, world, pieces, 1, false);
        host.set_vessels(vessels);
        lent.init(sim.felling, physics, feed.bodies, world.ground().params().sea_level);
        lent.bed = [this](float x, float z) { return world.ground().height(x, z); };
        lent.where = [this](int id, float feet[3]) {
            const Person* p = person(id);
            if (p) for (int k = 0; k < 3; ++k) feet[k] = p->feet[k];
            return p != nullptr;
        };
        lent.tell = [this](int id, const engine::server::Event& e) { link.post(id, e); };
        host.set_logs(lent);
        host.helmed = [this](uint32_t id, int player) {
            const engine::build::Raft* r = vessels.find(id);
            if (r && player > 1) feed.bodies.take_helm(id, engine::server::Helm::there(*r), feed.time());
            else feed.bodies.leave_helm(id);
        };
        host.crewed = [this](uint32_t id, int but) {
            for (const Person& p : people) if (p.id != but && p.on == id) return true;
            return false;
        };
        feed.bodies.steers = [this](int player, uint32_t id) { const engine::build::Raft* r = vessels.find(id); return r && r->helm == player; };
        feed.bodies.deck = [this](uint32_t id, const float on[3], float at[3]) { return vessels.deck(id, on, at); };
        host.body = [this](int id, engine::server::Host::Body& b) {
            for (const Person& p : people) {
                if (p.id != id) continue;
                for (int k = 0; k < 3; ++k) b.feet[k] = b.at[k] = p.feet[k];
                return true;
            }
            return false;
        };
        host.frame_time = [this] { return float(t); };
        link.init(host);
        feed.init(stores(), link);
        feed.where = [this](int id, float to[2]) {
            const Person* p = person(id);
            if (p) { to[0] = p->feet[0]; to[1] = p->feet[2]; }
            return p != nullptr;
        };
        link.on_amiss = [this](int id, engine::server::What w, uint64_t key) { feed.amiss(id, w, key); };
        link.on_places = [this](int id, bool up, const engine::server::Places& p) { if (up) feed.bodies.take(id, p, feed.time()); };
        feed.people = [this](std::vector<engine::server::Place>& out) {
            for (const Person& p : people)
                if (!p.elsewhere) { out.push_back(body(p)); looks.set(p.id, p.look, feed.time()); }
        };
        host.look = [this](int id, const engine::server::PersonState& s, double when) { looks.set(id, s, feed.bodies.look(id, s, when, feed.time())); };
        link.on_event = [this](int id, const engine::server::Event& e) {
            Person* p = person(id);
            if (!p) return;
            engine::server::Request q = asking(*p, engine::server::Ask::Take);
            q.target = e.drop;
            q.count = (std::min)(e.count, p->room);
            link.ask(id, q, [this, id](const engine::server::Answer& a) { pocket(id, a); });
        };
        people.assign(1, Person());
        stand(people[0], s.x, s.z);
        return true;
    }

    // Everything in it that a joiner is told of.
    engine::server::Stores stores() const {
        engine::server::Stores q;
        Server& me = const_cast<Server&>(*this);
        q.world = &me.world;
        q.builds = &me.builds;
        q.mining = &me.mining;
        q.felling = &me.sim.felling;
        q.items = &items;
        q.creatures = &me.sim.creatures;
        q.suffering = &me.sim.afflicted;
        q.sim = &me.sim;
        q.looks = &me.looks;
        q.vessels = &me.vessels;
        return q;
    }

    static engine::server::Place body(const Person& p) {
        engine::server::Place b;
        b.of = engine::server::Place::Of::Person;
        b.key = uint64_t(p.id);
        for (int k = 0; k < 3; ++k) b.pos[k] = p.feet[k];
        b.yaw = p.yaw;
        b.on = p.on;
        if (p.on) { for (int k = 0; k < 3; ++k) b.pos[k] = p.on_at[k]; b.yaw = p.on_yaw; }
        b.speed = p.speed;
        b.pitch = p.pitch;
        b.crouched = p.crouched;
        b.swimming = p.swimming;
        b.grounded = p.grounded;
        b.stagger = p.stagger;
        b.act = p.act;
        b.act_t = p.act_t;
        b.with = p.with;
        return b;
    }

    Person* person(int id) {
        for (Person& p : people) if (p.id == id) return &p;
        return nullptr;
    }
    // A request from where somebody stands, their hand at head height.
    engine::server::Request asking(const Person& p, engine::server::Ask a) const {
        engine::server::Request q;
        q.ask = a;
        for (int k = 0; k < 3; ++k) q.from[k] = p.feet[k];
        q.from[1] += 1.55f;
        return q;
    }
    void pocket(int id, const engine::server::Answer& a) {
        Person* p = person(id);
        if (p && a.ok) for (const engine::server::Stack& s : a.gives) { p->bag[s.item] += s.count; p->room -= s.count; }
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
        world.stream_forage(0.0f, 0.0f, 0.0f, wait);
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
        if (!read(dir + "/rafts.txt", err, [&](std::string& e) { return vessels.load(dir + "/rafts.txt", fid, e); })) return false;
        vessels.let_go(1);                       // whoever steered as it was saved is not here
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
        // What they have asked for since the last step, before anything moves.
        link.update(float(dt));
        for (Person& p : people) {
            engine::server::Place b;
            double when = 0.0;
            if (!p.elsewhere || !feed.bodies.at(p.id, b, when)) continue;
            float to[3];
            if (!feed.bodies.world(b, to)) continue;
            for (int k = 0; k < 3; ++k) { p.feet[k] = to[k]; p.on_at[k] = b.pos[k]; }
            p.on = b.on;
            p.on_yaw = p.yaw = b.yaw;
            p.speed = b.speed;
        }
        helm.follow(vessels, 1, [this](uint32_t id, engine::server::Tracks::Seen& to) { return feed.bodies.vessel_drawn(id, to); }, float(dt));
        vessels.step(float(dt));
        vessels.sunk().clear();
        vessels.rams().clear();
        vessels.thrown().clear();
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
        lent.step(float(dt), feed.time());
        sim.step_bodies(float(dt), float(dt));
        // A tree on somebody is theirs to feel, as a blow is.
        for (const engine::TreeFelling::PlayerHit& h : sim.felling.player_hits())
            for (Person& p : people) {
                p.trees += p.id == h.player ? 1 : 0;
                felled_on += p.id == h.player && p.judges ? h.damage : 0.0f;
            }
        sim.felling.clear_player_hits();
        std::vector<engine::Drops::Target> to;
        for (const Person& p : people) {
            engine::Drops::Target m;
            m.player = p.id;
            for (int k = 0; k < 3; ++k) m.at[k] = p.feet[k];
            m.at[1] += 0.94f;
            to.push_back(m);
        }
        host.tend(float(dt));
        host.carry(float(dt), to, [this](int id, const engine::server::Event& e) { link.tell(id, e); });
        feed.update(float(dt), clock.rate());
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

int join_it(Server& s);

int run(const std::string& dir, double seconds, bool join) {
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
    if (join) return join_it(*s);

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
bool tree_with_room(Server& s, TreeInstance& out, float lean[3], float& tall, float& trunk, bool thick = false, float thickest = 1.0e9f) {
    const std::vector<TreeInstance> st = s.world.tree_field().standing();
    bool found = false;
    float best = 28.0f;
    for (const TreeInstance& c : st) {
        float base[3], h = 0.0f, r = 0.0f, q[4];
        int hits = 0;
        const float d = std::hypot(c.x - s.at[0], c.z - s.at[1]);
        if (d > (thick ? 150.0f : best) || d < 4.0f || !s.sim.felling.tree_info(c.id, base, h, r, hits) || h < 8.0f || h > (thick ? 30.0f : 18.0f) || r < 0.1f || r > thickest) continue;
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
    // WHAT A TREE BEARS (archetypes.json `fruit`): by its own id, so the same wherever it
    // is asked; of a real thing; and none from the kinds that bear nothing.
    int bears = -1, stray = 0;
    for (size_t k = 0; k < s->sim.props.species.size(); ++k) {
        const engine::PropShapes::Species& sp = s->sim.props.species[k];
        if (sp.fruit.empty()) { for (uint32_t id = 0; id < 500; ++id) stray += F.fruit_of(id * 7919u, int(k)) != 0; continue; }
        bears = int(k);
        int with = 0, least = 99, most = 0;
        for (uint32_t id = 0; id < 20000; ++id) {
            const int n = F.fruit_of(id * 65537u + 11u, int(k));
            if (n <= 0) continue;
            ++with;
            least = (std::min)(least, n);
            most = (std::max)(most, n);
        }
        std::snprintf(line, sizeof line, "%.1f%% of trees of kind %d bear %s (%.0f%% meant), %d to %d of them", with / 200.0, int(k), sp.fruit.c_str(), double(sp.fruit_chance) * 100.0, least, most);
        check(std::fabs(with / 20000.0 - sp.fruit_chance) < 0.02 && least == sp.fruit_min && most == sp.fruit_max && s->sim.items && s->sim.items->find(sp.fruit) >= 0, line);
    }
    check(bears >= 0 && stray == 0, "and no other kind bears anything");
    // No olive grows near the start: the one felled here is given its fruit.
    if (bears >= 0) {
        engine::PropShapes::Species& sp = s->sim.props.species[size_t(tree.species)];
        const engine::PropShapes::Species& o = s->sim.props.species[size_t(bears)];
        sp.fruit = o.fruit; sp.fruit_chance = 1.0f; sp.fruit_min = o.fruit_min; sp.fruit_max = o.fruit_max;
    }
    const int due = F.fruit_of(tree.id, int(tree.species));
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
    {
        int lots = 0, n = 0;
        float off = 0.0f, up = 0.0f;
        for (const engine::Drops::Drop& d : s->world.drops().drops()) {
            if (bears < 0 || d.item != s->sim.props.species[size_t(bears)].fruit) continue;
            ++lots;
            n += d.count;
            off = std::hypot(d.pos[0] - tree.x, d.pos[2] - tree.z);
            up = d.pos[1] - s->world.ground_below(d.pos[0], d.pos[2], d.pos[1] + 1.0f);
        }
        std::snprintf(line, sizeof line, "its crown leaves %d of the %d it bore, in %d lot, %.1f m from the stump and %.2f m over the ground", n, due, lots, double(off), double(up));
        check(due > 0 && n == due && lots == 1 && off > 0.3f * tall && off < 2.0f * tall && up > -0.2f && up < 1.0f, line);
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

// Whether everything a request of its kind is meant to carry came through: said here
// apart from the list that writes and reads it.
bool same_tale(const engine::server::Tale& a, const engine::server::Tale& b) {
    return a.deed == b.deed && a.item == b.item && a.count == b.count && a.name == b.name && a.text == b.text && a.is == b.is && a.num == b.num &&
           a.at[0] == b.at[0] && a.at[1] == b.at[1] && a.at[2] == b.at[2] && a.site == b.site && a.creature == b.creature && a.own == b.own;
}
bool same_request(const engine::server::Request& a, const engine::server::Request& b) {
    using engine::server::Ask;
    auto v3 = [](const float x[3], const float y[3]) { return x[0] == y[0] && x[1] == y[1] && x[2] == y[2]; };
    auto stacks = [&] {
        if (a.stacks.size() != b.stacks.size()) return false;
        for (size_t i = 0; i < a.stacks.size(); ++i)
            if (a.stacks[i].item != b.stacks[i].item || a.stacks[i].count != b.stacks[i].count || a.stacks[i].wear != b.stacks[i].wear) return false;
        return true;
    };
    if (a.ask != b.ask || a.player != b.player || a.id != b.id || !v3(a.from, b.from)) return false;
    const bool at = v3(a.point, b.point), way = v3(a.dir, b.dir), to = a.target == b.target, hard = a.damage == b.damage;
    switch (a.ask) {
    case Ask::StrikeCreature: {
        bool ok = to && at && way && hard && a.serial == b.serial && a.thrown == b.thrown && a.poise == b.poise && a.sneak_mult == b.sneak_mult;
        for (int i = 0; i < engine::kDamageTypes; ++i) ok = ok && a.types.share[i] == b.types.share[i];
        for (int i = 0; i < engine::kConditions; ++i) ok = ok && a.builds[i] == b.builds[i];
        return ok;
    }
    case Ask::StrikeWood: return to && at && hard && a.piece == b.piece && a.tier == b.tier;
    case Ask::StrikeSapling: return to && at && way;
    case Ask::StrikeOre: return to && at && way && hard && a.tier == b.tier;
    case Ask::StrikePiece: return to && at && hard;
    case Ask::Dig: return at && way && v3(a.hit, b.hit) && a.radius == b.radius && a.fill == b.fill && a.item == b.item;
    case Ask::Place: return at && a.type == b.type && a.turn[0] == b.turn[0] && a.turn[1] == b.turn[1] && stacks();
    case Ask::Toss: return at && v3(a.vel, b.vel) && stacks();
    case Ask::Chest: return to && a.count == b.count;
    case Ask::StorePut: case Ask::StoreTake: return to && a.slot == b.slot && stacks();
    case Ask::StoreMove: return to && a.slot == b.slot && a.into == b.into && a.count == b.count;
    case Ask::Draw: return stacks();
    case Ask::PickUp: return to && at && a.count == b.count && a.by == b.by;
    case Ask::Take: case Ask::Fire: return to && a.count == b.count;
    case Ask::TakeGrave: return to && stacks();
    case Ask::SetDown: return at && stacks();
    case Ask::CookPut: return to && a.item == b.item;
    case Ask::Look: return a.person == b.person && a.when == b.when;
    case Ask::Wake: case Ask::Sleep: return to && at;
    case Ask::Ping: return at;
    case Ask::Judge: return to && a.serial == b.serial && a.by == b.by && a.item == b.item;
    case Ask::Helm: return to && a.count == b.count && (a.count == 1 || (at && a.turn[0] == b.turn[0] && a.turn[1] == b.turn[1] && v3(a.vel, b.vel) && a.tier == b.tier));
    case Ask::Shove: return to && way && hard;
    case Ask::Hold: {
        bool ok = to && a.count == b.count;
        if (ok && a.count == 0) { ok = at && v3(a.vel, b.vel) && v3(a.spin, b.spin); for (int k = 0; k < 4; ++k) ok = ok && a.rot[k] == b.rot[k]; }
        return ok;
    }
    case Ask::Lean: return to && at && v3(a.vel, b.vel);
    case Ask::Ram: return to && at && hard;
    case Ask::Grave: return at && stacks();
    case Ask::Know: {
        bool ok = a.known.who == b.known.who && a.known.upto == b.known.upto && a.known.last == b.known.last && a.known.held == b.known.held &&
                  a.known.sites == b.known.sites && a.known.notes.size() == b.known.notes.size();
        for (size_t i = 0; ok && i < a.known.notes.size(); ++i) ok = same_tale(a.known.notes[i], b.known.notes[i]);
        return ok;
    }
    case Ask::Talk: return to && a.serial == b.serial && stacks();
    case Ask::Heard: return to && a.name == b.name && a.count == b.count && stacks();
    case Ask::Visited: return a.name == b.name;
    case Ask::Site: return to && a.item == b.item && stacks();
    case Ask::Got: return a.item == b.item && a.count == b.count;
    case Ask::Throw: {
        bool turn = true;
        for (int k = 0; k < 4; ++k) turn = turn && a.rot[k] == b.rot[k];
        return at && turn && a.item == b.item && a.count == b.count && a.wear == b.wear && v3(a.vel, b.vel) && v3(a.spin, b.spin);
    }
    default: return to;
    }
}
bool same_answer(const engine::server::Answer& a, const engine::server::Answer& b) {
    using engine::server::Ask;
    if (a.ask != b.ask || a.id != b.id || a.ok != b.ok || a.why != b.why) return false;
    const bool gives = a.gives.size() == b.gives.size() &&
                       (a.gives.empty() || (a.gives[0].item == b.gives[0].item && a.gives[0].count == b.gives[0].count && a.gives[0].wear == b.gives[0].wear));
    const bool health = a.left == b.left && a.whole == b.whole;
    switch (a.ask) {
    case Ask::StrikeCreature: return a.died == b.died && a.sneak == b.sneak && a.npc == b.npc && a.through == b.through;
    case Ask::StrikeWood: return a.result == b.result && a.piece == b.piece && a.tree == b.tree && a.stage == b.stage && a.hits == b.hits &&
                                 a.need == b.need && a.wood == b.wood && a.need_tier == b.need_tier;
    case Ask::StrikeSapling: return a.gone == b.gone && gives;
    case Ask::StrikeOre: return a.gone == b.gone && a.broken == b.broken && health;
    case Ask::StrikePiece: return a.gone == b.gone && health;
    case Ask::Dig: return a.voxels == b.voxels && a.broken == b.broken;
    case Ask::Place: case Ask::PickUp: case Ask::Throw: case Ask::Grave: case Ask::Toss: return a.target == b.target;
    case Ask::Take: return a.held == b.held && a.again == b.again && a.by == b.by && gives;
    case Ask::Fire: return a.result == b.result;
    case Ask::CookPut: return a.lit == b.lit;
    case Ask::Ram: return health;
    case Ask::SetDown: case Ask::Look: case Ask::Wake: case Ask::Judge: case Ask::Sleep: case Ask::Ping: case Ask::Helm: case Ask::Shove: case Ask::Hold: case Ask::Lean: return true;
    case Ask::Know: case Ask::Talk: case Ask::Heard: case Ask::Visited: case Ask::Site: case Ask::Got: case Ask::Chest: case Ask::StoreMove: case Ask::Draw: return true;
    default: return gives;
    }
}

// --- the world's changes, sent out (feed.h, mirror.h) ---------------------------------

using engine::server::Event;
using engine::server::Tell;
using engine::server::What;

// Every field of the two, whatever `tell` and `what` make of them: the host put
// nothing in an event that is not sent, or somebody alone would see what nobody
// else does.
bool all_of_it(const Event& a, const Event& b) {
    auto are = [](const auto* x, const auto* y, int n) { for (int k = 0; k < n; ++k) if (!(x[k] == y[k])) return false; return true; };
    const auto &c = a.clock, &d = b.clock;
    if (!(a.tell == b.tell && a.drop == b.drop && a.item == b.item && a.count == b.count && a.by == b.by && a.what == b.what && a.key == b.key &&
          a.last == b.last && a.whole == b.whole && a.marks == b.marks && a.when == b.when && a.cuts == b.cuts && a.died == b.died && a.text == b.text && a.upto == b.upto &&
          a.abed == b.abed && a.wanted == b.wanted && a.passing == b.passing && a.player == b.player && are(a.at, b.at, 3) && are(a.push, b.push, 3) && same_tale(a.tale, b.tale))) return false;
    const auto &g = a.creature, &h = b.creature;
    if (!(g.id == h.id && g.kind == h.kind && g.stars == h.stars && g.health == h.health && g.anim == h.anim && g.bleeding == h.bleeding &&
          g.burning == h.burning && g.moving == h.moving && are(g.pos, h.pos, 3) && g.yaw == h.yaw)) return false;
    if (!(c.game_s == d.game_s && c.play_s == d.play_s && c.rate == d.rate && c.start == d.start && c.storm == d.storm && c.wind == d.wind &&
          c.heading == d.heading && c.swell == d.swell && c.rain == d.rain)) return false;
    if (!(are(a.dig.at, b.dig.at, 3) && a.dig.radius == b.dig.radius && a.dig.fill == b.dig.fill && a.dig.material == b.dig.material)) return false;
    if (!(a.brick.first == b.brick.first && a.brick.last == b.brick.last && a.brick.word == b.brick.word && a.brick.mask == b.brick.mask &&
          a.brick.density == b.brick.density && a.brick.material == b.brick.material)) return false;
    const auto &p = a.piece, &q = b.piece;
    if (!(p.type == q.type && are(p.pos, q.pos, 3) && are(p.turn, q.turn, 2) && p.health == q.health && p.placed_s == q.placed_s &&
          p.grounded == q.grounded && p.world == q.world && p.out == q.out && p.doused == q.doused && p.burns_until == q.burns_until &&
          p.doused_at == q.doused_at && p.cooked_at == q.cooked_at && are(p.rule, q.rule, 4) && are(p.cooked, q.cooked, 4) && p.store.size() == q.store.size() && p.used == q.used)) return false;
    for (size_t i = 0; i < p.store.size(); ++i)
        if (p.store[i].item != q.store[i].item || p.store[i].count != q.store[i].count || p.store[i].wear != q.store[i].wear) return false;
    const auto &t = a.tree, &u = b.tree;
    if (!(t.damage == u.damage && t.felled == u.felled && t.stump == u.stump && t.model == u.model && t.scale == u.scale &&
          are(t.base, u.base, 3) && are(t.rot, u.rot, 4))) return false;
    const auto &l = a.log, &m = b.log;
    if (!(l.tree == m.tree && l.model == m.model && l.stage == m.stage && l.crowned == m.crowned && l.moving == m.moving && l.scale == m.scale &&
          l.held == m.held && l.lo == m.lo && l.hi == m.hi && l.health == m.health && are(l.pos, m.pos, 3) && are(l.rot, m.rot, 4))) return false;
    if (!(a.ore.taken == b.ore.taken && a.ore.left == b.ore.left && a.plant.picked == b.plant.picked && a.plant.when == b.plant.when &&
          a.plant.blows == b.plant.blows)) return false;
    const auto &x = a.lying, &y = b.lying;
    if (!(x.item == y.item && x.count == y.count && x.shape == y.shape && are(x.pos, y.pos, 3) && are(x.rot, y.rot, 4) && x.spawn_s == y.spawn_s &&
          x.wear == y.wear && x.flying == y.flying && x.lit == y.lit && x.stuck == y.stuck && x.tossed == y.tossed && x.pulled == y.pulled && x.thrower == y.thrower &&
          x.puller == y.puller && x.by == y.by && x.owner == y.owner && x.contents.size() == y.contents.size())) return false;
    if (!(a.person == b.person)) return false;
    const auto &v = a.vessel, &w = b.vessel;
    if (!(v.type == w.type && v.health == w.health && v.helm == w.helm && v.sinking == w.sinking && v.moving == w.moving && v.launching == w.launching && v.sink_s == w.sink_s &&
          are(v.at, w.at, 2) && v.yaw == w.yaw && v.ladder == w.ladder)) return false;
    for (size_t i = 0; i < x.contents.size(); ++i)
        if (x.contents[i].item != y.contents[i].item || x.contents[i].count != y.contents[i].count || x.contents[i].wear != y.contents[i].wear) return false;
    return true;
}

// ... and of a place, whatever it is of.
bool all_of_it(const engine::server::Place& a, const engine::server::Place& b) {
    for (int k = 0; k < 4; ++k) if (a.rot[k] != b.rot[k] || (k < 3 && a.pos[k] != b.pos[k])) return false;
    return a.of == b.of && a.key == b.key && a.ago == b.ago && a.pace == b.pace && a.cuts == b.cuts && a.still == b.still && a.yaw == b.yaw &&
           a.speed == b.speed && a.grounded == b.grounded && a.swimming == b.swimming && a.anim == b.anim && a.blow == b.blow && a.lands == b.lands &&
           a.at == b.at && a.stagger == b.stagger && a.fore == b.fore && a.crouched == b.crouched && a.act == b.act &&
           a.act_t == b.act_t && a.with == b.with && a.pitch == b.pitch && a.on == b.on;
}
// One of each, with something in every field.
// `kept`: whether what is sent of each is what was put in it, as near as it is sent.
std::vector<engine::server::Place> one_of_each_place(bool* kept = nullptr) {
    std::vector<engine::server::Place> all;
    if (kept) *kept = true;
    for (int k = 0; k < int(engine::server::Place::Of::kCount); ++k) {
        engine::server::Place p;
        p.of = engine::server::Place::Of(k);
        p.key = p.of == engine::server::Place::Of::Person ? 7 : 0x123456789Aull;
        p.ago = 0.0312f; p.pace = 2; p.cuts = 5; p.still = true;
        p.pos[0] = -8120.503f; p.pos[1] = 41.259f; p.pos[2] = 19999.9f;
        p.rot[0] = 0.5f; p.rot[1] = -0.1f; p.rot[2] = 0.7f; p.rot[3] = 0.5f;
        p.yaw = -2.5f; p.speed = 5.04f; p.grounded = false; p.swimming = true;
        p.anim = 2; p.blow = true; p.lands = -0.2504f; p.at = 3; p.stagger = 0.613f; p.fore = true;
        p.crouched = true; p.act = engine::server::Act::Throw; p.act_t = -0.8125f; p.with = 300; p.pitch = -0.7f; p.on = 70001u;
        if (p.of == engine::server::Place::Of::Vessel) p.with = 4;
        const engine::server::Place q = p;
        engine::server::as_sent(p);
        all.push_back(p);
        if (!kept) continue;
        auto near_to = [](float a, float b, float by) { return std::fabs(a - b) <= by; };
        bool ok = p.of == q.of && p.key == q.key && p.pace == q.pace && p.cuts == q.cuts && p.still == q.still && near_to(p.ago, q.ago, 1.0e-4f);
        for (int c = 0; c < 3; ++c) ok = ok && near_to(p.pos[c], q.pos[c], 0.0025f);
        const bool person = p.of == engine::server::Place::Of::Person;
        if (person) ok = ok && p.on == q.on;
        if (p.of == engine::server::Place::Of::Vessel)
            ok = ok && near_to(std::remainder(p.yaw - q.yaw, 6.2831853f), 0.0f, 1.0e-3f) && near_to(p.speed, q.speed, 0.06f) && p.with == q.with;
        else if (person || p.of == engine::server::Place::Of::Creature)
            ok = ok && near_to(std::remainder(p.yaw - q.yaw, 6.2831853f), 0.0f, 1.0e-3f) && near_to(p.speed, q.speed, 0.06f) && p.grounded == q.grounded &&
                 p.swimming == q.swimming && near_to(p.stagger, q.stagger, 0.02f) && p.fore == q.fore &&
                 (person ? p.crouched && p.act == q.act && p.with == q.with && near_to(p.act_t, q.act_t, 1.0e-3f) && near_to(p.pitch, q.pitch, 0.01f)
                         : p.anim == q.anim && p.blow && near_to(p.lands, q.lands, 1.0e-3f) && p.at == q.at);
        else for (int c = 0; c < 4; ++c) ok = ok && near_to(p.rot[c], q.rot[c], 1.0e-4f);
        *kept = *kept && ok;
    }
    return all;
}

engine::server::PersonState one_look() {
    engine::server::PersonState s;
    s.name = "Ariadne of Knossos";
    s.there = s.lit = s.on_arm = s.bleeding = s.burning = s.hidden = true;
    for (int k = 0; k < engine::server::kWorn; ++k) s.wears[k] = 300 + k;
    s.hand = 41;
    return s;
}

// One of every kind of event, with something in every field that kind has.
std::vector<Event> one_of_each() {
    std::vector<Event> all;
    auto add = [&](Tell t, What w = What::Brick) -> Event& {
        Event e;
        e.tell = t;
        e.what = w;
        if (t == Tell::Thing || t == Tell::Gone) e.key = w == What::Brick || w == What::Log || w == What::Ore ? 0x123456789Aull : 0x89ABCDEFull;
        if ((t == Tell::Thing || t == Tell::Gone) && engine::server::moves(w)) { e.when = 1234.5678; e.cuts = 5; }
        e.died = t == Tell::Gone && w == What::Creature;
        all.push_back(e);
        return all.back();
    };
    auto pose = [](float p[3], float r[4]) { p[0] = -812.5f; p[1] = 41.25f; p[2] = 77.0f; r[0] = 0.5f; r[1] = -0.5f; r[2] = 0.5f; r[3] = 0.5f; };
    { Event& e = add(Tell::Arrived); e.drop = 6; e.item = 7; e.count = 8; e.by = 1; }
    { Event& e = add(Tell::Clock); e.clock = {123456.75, 987.5, 48.0f, -300.25, 0.5f, 6.0f, 1.5f, 2.0f, 0.75f}; }
    { Event& e = add(Tell::Dig); e.dig.at[0] = 4.5f; e.dig.at[1] = -3.0f; e.dig.at[2] = 99.5f; e.dig.radius = 0.5f; e.dig.fill = true; e.dig.material = 3; }
    {
        Event& e = add(Tell::Thing, What::Brick);
        e.brick.first = e.brick.last = true;
        e.brick.word = 7;
        e.brick.mask = {0x80000001u, 0u, 0u, 5u, 0u, 0u, 0u, 0u, 0u, 1u};
        e.brick.density = {0.25f, -1.5f, 3.0f, -0.001f, 0.125f};
        e.brick.material = {1, 2, 1, 1, 0};
    }
    {
        Event& e = add(Tell::Thing, What::Piece);
        float r[4];
        pose(e.piece.pos, r);
        e.piece.type = 9; e.piece.turn[0] = 0.6f; e.piece.turn[1] = -0.8f; e.piece.health = 45.5f; e.piece.placed_s = 1000.5;
        e.piece.grounded = e.piece.world = e.piece.out = e.piece.doused = true;
        e.piece.burns_until = 90000.0; e.piece.doused_at = 5000.25; e.piece.cooked_at = 5100.5;
        for (int k = 0; k < 4; ++k) { e.piece.rule[k] = k - 1; e.piece.cooked[k] = 1.5f * float(k); }
        e.piece.store = {{4, 12, 0.0f}, {}, {9, 1, 0.625f}};
        e.piece.used = 3;
    }
    { Event& e = add(Tell::Thing, What::Tree); e.tree.damage = 12.5f; e.tree.felled = e.tree.stump = true; e.tree.model = 21; e.tree.scale = 1.25f; pose(e.tree.base, e.tree.rot); }
    {
        Event& e = add(Tell::Thing, What::Log);
        e.log.tree = 77; e.log.held = 3; e.log.model = 3; e.log.stage = 1; e.log.crowned = e.log.moving = true; e.log.scale = 0.75f; e.log.lo = 0.5f; e.log.hi = 6.0f; e.log.health = 80.0f;
        pose(e.log.pos, e.log.rot);
    }
    { Event& e = add(Tell::Thing, What::Ore); e.ore.taken = 22.0f; e.ore.left = 0.375f; }
    { Event& e = add(Tell::Thing, What::Plant); e.plant.picked = true; e.plant.when = 7777.5; e.plant.blows = 2; }
    {
        Event& e = add(Tell::Thing, What::Drop);
        pose(e.lying.pos, e.lying.rot);
        e.lying.count = 13; e.lying.shape = int(engine::Drops::Shape::Grave); e.lying.spawn_s = 55.5; e.lying.wear = 0.5f;
        e.lying.flying = e.lying.lit = e.lying.stuck = e.lying.tossed = e.lying.pulled = true; e.lying.thrower = 2; e.lying.puller = 3; e.lying.by = 2;
        e.lying.owner = "Odysseus"; e.lying.contents = {{4, 12, 0.0f}, {9, 1, 0.625f}};
    }
    {
        Event& e = add(Tell::Thing, What::Creature);
        float r[4];
        pose(e.creature.pos, r);
        e.creature.id = 12; e.creature.kind = 3; e.creature.stars = 2; e.creature.health = 31.5f; e.creature.anim = 2; e.creature.yaw = -2.5f;
        e.creature.bleeding = e.creature.burning = e.creature.moving = true;
    }
    add(Tell::Thing, What::Person).person = one_look();
    {
        Event& e = add(Tell::Thing, What::Vessel);
        e.vessel.type = 12; e.vessel.health = 133.5f; e.vessel.helm = 3; e.vessel.sinking = e.vessel.moving = e.vessel.launching = true; e.vessel.sink_s = 1.25f;
        e.vessel.at[0] = -812.5f; e.vessel.at[1] = 77.0f; e.vessel.yaw = -2.5f; e.vessel.ladder = 4;
    }
    for (int k = 0; k < int(What::kCount); ++k) add(Tell::Gone, What(k));
    { Event& e = add(Tell::Marks, What::Piece); e.key = 5; e.last = 900; e.marks = {{5, 0u}, {6, 0xDEADBEEFu}, {900, 1u}}; }
    add(Tell::Ready).whole = true;
    { Event& e = add(Tell::Burst); e.key = 4567; e.when = 123.625; }
    add(Tell::Said).text = "The rain puts out the campfire";
    add(Tell::Save).upto = 4711;
    { Event& e = add(Tell::Night); e.abed = 2; e.wanted = 3; e.passing = true; }
    for (int k = 0; k < int(engine::server::Deed::kCount); ++k) {
        using engine::server::Deed;
        Event& e = add(Tell::Story);
        engine::server::Tale& t = e.tale;
        e.upto = 9001u + uint32_t(k);
        e.whole = (k & 1) != 0;
        t.deed = Deed(k);
        if (t.deed == Deed::Give || t.deed == Deed::Take) { t.item = 300; t.count = 7; }
        if (t.deed == Deed::Note) { t.name = "guide.pending.hermit"; t.is = engine::server::Tale::Number; t.num = -0.125; }
        if (t.deed == Deed::Mark) { t.name = "shrine"; t.text = "Satyr shrine"; t.site = 4000000000u; t.own = true; }
        if (t.deed == Deed::Journal) t.text = "The warden is dead. There is a key on his belt.";
        if (t.deed == Deed::Found) t.site = 77;
        if (t.deed == Deed::Talk) { t.name = "hermit_copper"; t.creature = 12; }
        if (t.deed == Deed::Visit) t.name = "rested";
        if (t.deed == Deed::Mark || t.deed == Deed::Talk) { t.at[0] = -812.5f; t.at[1] = 3.0f; t.at[2] = 77.0f; }
    }
    { Event& e = add(Tell::Strike); e.at[0] = -812.5f; e.at[2] = 77.0f; }
    { Event& e = add(Tell::Lean); e.key = 0x123456789Aull; e.at[0] = -812.5f; e.at[1] = 3.0f; e.at[2] = 77.0f; e.push[0] = 560.0f; e.push[1] = -12.5f; e.push[2] = 3.0f; }
    { Event& e = add(Tell::Ping); e.player = 4; e.at[0] = -812.5f; e.at[1] = 3.0f; e.at[2] = 77.0f; }
    return all;
}

// Somebody else's machine, as far as it goes: the same seed, and past that what it
// has been told.
struct Friend {
    int id = 0;
    GameWorld world;
    engine::build::Structures builds;
    engine::Mining mining;
    engine::TreeFelling felling;
    engine::mobs::Creatures creatures;
    engine::mobs::Sufferings suffering;
    engine::server::Looks looks;
    engine::build::Rafts vessels;
    engine::server::Helm helm;
    engine::server::Stores stores;
    engine::server::Mirror mirror;
    engine::server::Watch watch;

    bool open(Server& s, int player, std::string& err) {
        id = player;
        if (!world.open(s.seed, err, 1, 1)) return false;
        builds.init(&s.pieces, nullptr);
        felling.init(&world, &s.sim.props, nullptr);
        felling.set_tuning(s.items.logs);
        stores.world = &world;
        stores.builds = &builds;
        stores.mining = &mining;
        stores.felling = &felling;
        stores.items = &s.items;
        creatures.set_table(&s.sim.table);
        stores.creatures = &creatures;
        stores.suffering = &suffering;
        stores.looks = &looks;
        vessel_world(vessels, world, s.pieces, player, true);
        stores.vessels = &vessels;
        mirror.init(stores);
        mirror.voice.say = [&s, this](const engine::server::Places& p) { s.link.cast(id, true, p); };
        mirror.voice.tell = [&s, this](const engine::server::PersonState& p, double when) {
            engine::server::Request q;
            q.ask = engine::server::Ask::Look;
            q.person = p;
            q.when = when;
            return s.link.ask(id, q, nullptr);
        };
        mirror.amiss = [&s, this](What w, const std::vector<uint64_t>& keys) { s.link.amiss(id, w, keys); };
        return true;
    }
};

// How two worlds differ, in a line. Drops round `p` alone.
std::string apart(const Server& s, const Friend& f, const Person& p, size_t& n) {
    std::vector<std::string> how;
    const float at[2] = {p.feet[0], p.feet[2]};
    n = engine::server::differences(s.stores(), f.stores, at, 150.0f, 4, how);
    std::string out;
    for (const std::string& h : how) out += (out.empty() ? "" : "; ") + h;
    return out;
}

// A SECOND WORLD, built from the seed and fed nothing but messages, ends up the
// host's: through memory, over a bad line and over a worse, one there from the start
// and one who joins part way.
void changes_test(const std::function<void(bool, const char*)>& check) {
    using namespace engine::server;
    using engine::Drops;
    char line[600];
    std::string err;
    std::unique_ptr<Server> s(new Server);
    if (!s->open(0, err)) { check(false, err.c_str()); return; }
    s->clock.set(12.0 * 3600.0);
    s->world.set_game_time(s->clock.seconds());
    s->world.set_rain(0.0f);
    s->sim.table.spawns.clear();
    s->settle();
    Simulation& S = s->sim;
    const float home[2] = {s->people[0].feet[0], s->people[0].feet[2]};
    auto somebody = [&](int id, float dx) {
        Person p;
        p.id = id;
        p.room = 1 << 20;
        s->stand(p, home[0] + dx, home[1]);
        s->people.push_back(p);
    };
    somebody(2, 6.0f);
    std::map<int, std::unique_ptr<Friend> > friends;
    // All that is said to them: whether it is all in its bytes, and what it was.
    size_t told = 0, short_of = 0;
    std::vector<Event> heard;                              // by friend 3, while `listen`
    bool listen = false;
    const auto arrives = s->link.on_event;
    s->link.on_event = [&](int id, const Event& e) {
        const auto f = friends.find(id);
        if (e.tell != Tell::Arrived && f != friends.end()) {
            Message m, back;
            m.kind = Kind::Events;
            m.first = 1;
            m.events.assign(1, e);
            std::vector<uint8_t> b;
            ++told;
            if (!encode(m, b) || !decode(b.data(), b.size(), back) || !all_of_it(e, back.events[0])) ++short_of;
            if (listen && id == 3) heard.push_back(e);
            f->second->mirror.hear(e);
        } else arrives(id, e);
    };
    auto step = [&](int n) {
        for (int i = 0; i < n; ++i) {
            s->step(kStep);
            for (auto& f : friends) f.second->mirror.update(float(kStep));
        }
    };
    auto join = [&](int id) {
        std::unique_ptr<Friend> f(new Friend);
        if (!f->open(*s, id, err)) { check(false, err.c_str()); return false; }
        friends[id] = std::move(f);
        s->feed.join(id);
        return true;
    };
    auto part = [&](int id) { s->feed.leave(id); s->link.forget(id); friends.erase(id); };
    // Until everything has stopped and everybody has been told: how long it took.
    auto quiet = [&]() {
        float t = 0.0f;
        for (; t < 90.0f; t += 0.5f) {
            step(30);
            bool busy = s->link.waiting() > 0;
            for (auto& f : friends) busy = busy || s->feed.owed(f.first) || s->link.backlog(f.first) || !f.second->mirror.whole();
            for (const Drops::Drop& d : s->world.drops().drops()) busy = busy || (Drops::lasting(d) && (d.flying || d.pulled));
            std::vector<uint64_t> logs;
            things(s->stores(), What::Log, logs);
            // One the sea laps at is never still for long.
            for (uint64_t k : logs) { if (t > 20.0f) break; Event e; busy = busy || (read(s->stores(), What::Log, k, e) && e.log.moving); }
            if (!busy) break;
        }
        step(40);
        return t;
    };
    // A log that wavers may be on its way here and lying there for as long as the
    // word takes to come: asked again a few times.
    auto same = [&](int id, const char* what) {
        size_t n = 0;
        std::string how;
        for (int i = 0; i < 6; ++i) {
            how = apart(*s, *friends[id], s->people[0], n);
            if (n == 0) break;
            step(25);
        }
        std::snprintf(line, sizeof line, "%s%s", what, (n ? ": " + std::to_string(n) + " things differ -- " + how : std::string()).c_str());
        return n == 0;
    };

    // --- what there is to do to a world, a piece at a time ---
    const int bench_t = s->pieces.find("workbench"), wall_t = s->pieces.find("wood_wall_2x2"), floor_t = s->pieces.find("wood_floor_2x2"),
              fire_t = s->pieces.find("campfire"), spit_t = s->pieces.find("cooking_station");
    const int pick = s->items.find("horn_pick"), axe = s->items.find("stone_axe"), mutton = s->items.find("raw_mutton");
    check(bench_t >= 0 && wall_t >= 0 && floor_t >= 0 && fire_t >= 0 && spit_t >= 0 && pick >= 0 && axe >= 0 && mutton >= 0, "the tables have what the script uses");
    auto me = [&]() -> Person& { return s->people[0]; };
    std::map<std::string, int> done;                       // what was asked for and done, by its name
    auto ask = [&](const Request& q, const char* what) { s->link.ask(1, q, [&done, what](const Answer& a) { done[what] += a.ok ? 1 : 0; }); };
    auto aim = [&](Request& q, float x, float y, float z) {
        q.point[0] = x; q.point[1] = y; q.point[2] = z;
        const float d[3] = {x - q.from[0], y - q.from[1], z - q.from[2]};
        const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) + 1e-6f;
        for (int k = 0; k < 3; ++k) q.dir[k] = d[k] / l;
    };
    auto ground = [&](float x, float z) { return s->world.ground_below(x, z, s->world.ground().height(x, z) + 6.0f); };
    auto place = [&](int type, float x, float z) {
        const float at[3] = {x, ground(x, z), z}, turn[4] = {0.0f, 0.38268343f, 0.0f, 0.92387953f};
        return s->builds.place(type, at, turn, s->clock.seconds(), true);
    };
    auto tree_by = [&](float x, float z, int hard, TreeInstance& out) {
        float best = 1.0e9f;
        for (const TreeInstance& k : s->world.tree_field().standing()) {
            const float d = std::hypot(k.x - x, k.z - z);
            if (S.props.species[size_t(k.species)].hardness <= hard && S.felling.tree_damage(k.id) <= 0.0f && d < best) { best = d; out = k; }
        }
        return best < 1.0e8f;
    };
    auto chop = [&](const TreeInstance& t, int blows) {
        for (int i = 0; i < blows; ++i) {
            Request q = s->asking(me(), Ask::StrikeWood);
            q.target = t.id;
            aim(q, t.x, me().feet[1] + 1.2f, t.z);
            q.damage = s->items.logs.chop_damage;
            q.tier = s->items[axe].tool.tier;
            ask(q, "chopped");
            step(12);
        }
    };
    // A session: everything there is that changes a world, `at` metres along from home,
    // at an easy pace. `midway` is called in the thick of it.
    auto session = [&](float along, const std::function<void()>& midway) {
        const float x0 = home[0] + along, z0 = home[1];
        s->stand(me(), x0, z0);
        step(20);
        // Holes with the pick, by the asking; a big one, a fill in it, one on a worker.
        for (int i = 0; i < 14; ++i) {
            Request q = s->asking(me(), Ask::Dig);
            const float x = std::round((x0 + 1.0f + 0.5f * float(i % 5)) * 2.0f) * 0.5f, z = std::round((z0 - 1.5f) * 2.0f) * 0.5f;
            aim(q, x, std::floor(ground(x, z) * 2.0f) * 0.5f, z);
            for (int k = 0; k < 3; ++k) q.hit[k] = q.point[k];
            q.radius = 0.5f;
            q.item = pick;
            ask(q, "dug");
            step(9);
        }
        done["big digs"] += s->world.dig(x0 + 9.0f, ground(x0 + 9.0f, z0 - 9.0f), z0 - 9.0f, 3.0f, -4.0f, 1) ? 1 : 0;
        step(3);
        done["big digs"] += s->world.dig(x0 + 10.0f, ground(x0 + 10.0f, z0 - 9.0f), z0 - 9.0f, 1.5f, 4.0f, 2) ? 1 : 0;
        done["craters"] += s->world.dig_async(x0 + 24.0f, ground(x0 + 24.0f, z0 - 20.0f), z0 - 20.0f, 7.0f, -4.0f, 1) ? 1 : 0;
        // A house, and what goes wrong with one.
        std::vector<uint32_t> wall;
        for (int i = 0; i < 8; ++i) { wall.push_back(place(i % 3 ? wall_t : floor_t, x0 - 6.0f + 2.0f * float(i), z0 + 7.0f)); step(7); }
        for (int i = 0; i < 6; ++i) { S.take_blow(wall[size_t(i) % 3], 9.0f + float(i)); step(2); }
        done["knocked down"] += S.take_blow(wall[3], 1.0e6f) ? 1 : 0;
        done["taken down"] += s->builds.remove(wall[4]) ? 1 : 0;
        done["the world's"] += s->builds.set_world_owned(wall[5]) ? 1 : 0;
        // A fire fed, rained on, lit again; meat over another.
        const uint32_t fire = place(fire_t, x0 + 1.5f, z0 + 2.0f), hearth = place(fire_t, x0 - 2.0f, z0 + 2.0f), spit = place(spit_t, x0 - 2.0f, z0 + 2.0f);
        Request q = s->asking(me(), Ask::Fire);
        q.target = fire;
        q.count = 1;
        ask(q, "fed");
        q = s->asking(me(), Ask::CookPut);
        q.target = spit;
        q.item = mutton;
        ask(q, "put on");
        step(60);
        done["doused"] += s->builds.douse(fire, s->clock.seconds()) ? 1 : 0;
        step(20);
        if (along > 0.0f) done["lit again"] += s->builds.relight(fire, s->clock.seconds()) ? 1 : 0;
        done["fed"] += s->builds.add_fuel(hearth, s->clock.seconds(), 1);
        // A chest filled, sorted and drawn on, and something thrown down by it.
        const uint32_t chest = place(s->pieces.find("chest"), x0 - 3.5f, z0 + 1.0f);
        const int logs = s->items.find("wood"), worn = s->items.find("stone_axe");
        q = s->asking(me(), Ask::Chest);
        q.target = chest;
        q.count = 1;
        ask(q, "opened");
        step(20);
        for (const engine::server::Stack& k : {engine::server::Stack{logs, 30, 0.0f}, engine::server::Stack{worn, 1, 0.625f}}) {
            q = s->asking(me(), Ask::StorePut);
            q.target = chest;
            q.stacks = {k};
            ask(q, "stored");
        }
        step(20);
        q = s->asking(me(), Ask::StoreMove);
        q.target = chest;
        q.slot = 1;
        q.into = 6;
        ask(q, "sorted");
        q = s->asking(me(), Ask::Draw);
        q.stacks = {{logs, 11, 0.0f}};
        ask(q, "drawn on");
        q = s->asking(me(), Ask::Toss);
        for (int k = 0; k < 3; ++k) q.point[k] = me().feet[k] + (k == 1 ? 1.0f : 0.0f);
        q.stacks = {{worn, 1, 0.25f}};
        ask(q, "thrown down");
        step(20);
        if (midway) midway();
        // Trees: one struck and left, one felled and cut up, one torn out.
        TreeInstance a, b;
        if (tree_by(x0 + 14.0f, z0 + 14.0f, 2, a)) { s->stand(me(), a.x + 1.4f, a.z); step(10); chop(a, 1); }
        if (tree_by(x0 - 14.0f, z0 + 14.0f, 2, b)) {
            s->stand(me(), b.x + 1.4f, b.z);
            step(10);
            for (int i = 0; i < 30 && !s->world.tree_field().is_felled(b.id); ++i) chop(b, 1);
            done["felled"] += s->world.tree_field().is_felled(b.id) ? 1 : 0;
            step(60 * 7);
            // Its log through, and one of the halves into rounds.
            for (int i = 0; i < 40; ++i) {
                std::vector<engine::TreeFelling::Shape> logs;
                S.felling.shapes(logs);
                const engine::TreeFelling::Shape* near_it = nullptr;
                int of_it = 0;
                for (const auto& l : logs) if (l.capsule && l.tree == b.id) { ++of_it; if (!near_it) near_it = &l; }
                if (!near_it || done["cut up"] > of_it * 100) break;
                engine::TreeFelling::WoodShape w;
                w.piece = true;
                w.key = near_it->id;
                const int r = S.felling.chop_wood(w, float(s->t), 40.0f, nullptr, 0);
                step(10);
                if (r == engine::TreeFelling::kChopSplit) ++done["split"];
                if (r == engine::TreeFelling::kChopBilleted) { ++done["cut up"]; break; }
            }
        }
        const float bang[3] = {x0 + 30.0f, ground(x0 + 30.0f, z0 + 40.0f), z0 + 40.0f};
        const engine::TreeFelling::BlastResult torn = S.felling.blast(bang, 9.0f, 12.0f, 9.0f);
        done["torn out"] += torn.uprooted;
        // Plants and saplings, and ore wherever the nearest is.
        engine::Forage& F = s->world.forage();
        int plants = 0, saplings = 0;
        const std::vector<worldgen::ForageInstance> grow = F.plants();
        for (const worldgen::ForageInstance& f : grow) {
            if (!F.ripe(f.id, s->clock.seconds()) || std::hypot(f.x - x0, f.z - z0) > 90.0f) continue;
            if (F.struck_kind(f.species) && saplings < 3) { ++saplings; F.strike(f.id, s->clock.seconds(), 1.0f, 0.0f); if (saplings == 1) for (int i = 0; i < 6; ++i) F.strike(f.id, s->clock.seconds(), 1.0f, 0.0f); }
            else if (!F.struck_kind(f.species) && plants < 4) { ++plants; done["picked"] += F.pick(f.id, s->clock.seconds()) > 0 ? 1 : 0; }
        }
        done["saplings"] += saplings;
        const std::vector<worldgen::RockInstance> rocks = s->world.rock_field().rocks();
        for (size_t i = 0; i < rocks.size() && i < 4; ++i) {
            const float health = 60.0f;
            const engine::Mining::Strike st = s->mining.strike(rocks[i].id, health, 2, i == 0 ? 100.0f : 14.0f * float(i));
            s->world.rock_field().set_mined(rocks[i].id, st.left);
            ++done["mined"];
        }
        // What lies about: a pile, one thrown out, worn things, a grave and some of it taken.
        s->stand(me(), x0, z0);
        step(10);
        const float by[3] = {x0 + 1.0f, me().feet[1] + 1.0f, z0 + 0.5f}, up[3] = {1.5f, 3.0f, 0.5f}, spin[3] = {2.0f, 1.0f, 0.0f};
        Drops& D = s->world.drops();
        const uint32_t pile = D.add("stone", 7, by, s->clock.seconds());
        D.add("stone", 2, by, s->clock.seconds());
        D.throw_out("raw_mutton", 3, by, up, spin, s->clock.seconds());
        D.set_wear(D.throw_out("stone_axe", 1, by, up, spin, s->clock.seconds()), 0.4f);
        const float grave_at[3] = {x0 - 4.0f, by[1], z0 - 4.0f};
        const uint32_t grave = D.add_grave("Somebody Else", {{"wood", 12, 0.0f}, {"stone_axe", 1, 0.5f}}, grave_at, s->clock.seconds());
        step(40);
        q = s->asking(me(), Ask::TakeGrave);
        q.target = grave;
        q.stacks = {{s->items.find("wood"), 5, 0.0f}};
        ask(q, "from the grave");
        me().room = 3;
        q = s->asking(me(), Ask::PickUp);
        q.target = pile;
        for (int k = 0; k < 3; ++k) q.point[k] = me().feet[k];
        ask(q, "picked up");
        step(90);
        me().room = 1 << 20;
        // Killed, and what it leaves.
        const float beast[3] = {x0 + 3.0f, ground(x0 + 3.0f, z0 + 1.0f), z0 + 1.0f};
        const uint32_t sheep = S.creatures.spawn_at(S.table.find("amalthea"), beast, 0.0f, s->clock.seconds());
        done["killed"] += S.die(sheep, 1) ? 1 : 0;
        step(60);
        // The night goes by at once.
        s->clock.advance(3.0 * 3600.0);
        s->world.set_game_time(s->clock.seconds());
        step(60);
    };

    const struct { float ping, loss; const char* how; } lines[] = {
        {0.0f, 0.0f, "through memory"}, {0.15f, 0.02f, "at 150 ms and 2% loss"}, {0.15f, 0.3f, "at 150 ms and 30% loss"}};
    float along = 0.0f;
    for (const auto& L : lines) {
        s->link.rough(L.ping, L.loss);
        done.clear();
        const Feed::Tally was = s->feed.tally;
        const uint64_t again = s->link.tally.again;
        told = short_of = 0;
        if (!join(2)) return;
        session(along, [&] {
            somebody(3, along + 3.0f);
            join(3);
            // Dug where they stand, before they can have been told of the ground there.
            for (int i = 0; i < 6; ++i) { s->world.dig(home[0] + along + 1.5f + 0.5f * float(i), ground(home[0] + along + 1.5f, home[1] - 1.5f), home[1] - 1.5f, 1.0f, -4.0f, 1); step(1); }
        });
        along += 60.0f;
        std::string missed;
        for (const char* k : {"dug", "big digs", "craters", "chopped", "felled", "split", "cut up", "torn out", "knocked down", "taken down", "the world's", "fed",
                              "put on", "doused", "picked", "saplings", "mined", "from the grave", "picked up", "killed"})
            if (done[k] <= 0) missed += std::string(missed.empty() ? "" : ", ") + k;
        std::snprintf(line, sizeof line, "%s: a session of everything that changes a world%s%s", L.how, missed.empty() ? "" : " -- it never: ", missed.c_str());
        check(missed.empty(), line);
        const float took = quiet();
        const bool one = same(2, "");
        const std::string a = line;
        const bool two = same(3, "");
        const std::string b = line;
        std::snprintf(line, sizeof line, "%s: one there all along has the host's world (%.1f s after the last of it)%s", L.how, double(took), a.c_str());
        check(one, line);
        std::snprintf(line, sizeof line, "%s: and so has one who joined in the thick of it%s", L.how, b.c_str());
        check(two, line);
        const Friend &f = *friends[2], &g = *friends[3];
        std::snprintf(line, sizeof line, "... by %llu digs, %llu bricks, %llu things and %llu gone, %llu digs as bricks where the ground was still to come; "
                      "sent again %llu; marks found nothing amiss (%llu looked at)",
                      static_cast<unsigned long long>(f.mirror.tally.digs + g.mirror.tally.digs), static_cast<unsigned long long>(f.mirror.tally.bricks + g.mirror.tally.bricks),
                      static_cast<unsigned long long>(f.mirror.tally.things + g.mirror.tally.things), static_cast<unsigned long long>(f.mirror.tally.gone + g.mirror.tally.gone),
                      static_cast<unsigned long long>(s->feed.tally.dig_as_bricks - was.dig_as_bricks), static_cast<unsigned long long>(s->link.tally.again - again),
                      static_cast<unsigned long long>(f.mirror.tally.marks + g.mirror.tally.marks));
        check(f.mirror.tally.amiss + g.mirror.tally.amiss == 0 && f.mirror.tally.refused + g.mirror.tally.refused == 0 && s->link.tally.bad == 0 &&
              f.mirror.tally.marks > 7 && s->feed.tally.dig_as_bricks > was.dig_as_bricks && (L.loss == 0.0f || s->link.tally.again > again), line);
        std::snprintf(line, sizeof line, "... all %zu events they were told of come out of their bytes with nothing left behind", told);
        check(told > 200 && short_of == 0, line);
        // The clock and the weather, and the trees over the holes.
        const engine::WeatherState &wa = s->world.weather_state(), &wb = g.world.weather_state();
        const double late = (s->clock.seconds() - g.mirror.game_time()) / double(s->clock.rate());
        GameWorld& theirs = friends[2]->world;
        theirs.keep_round(s->flat_round());
        theirs.stream_trees(0.0f, 0.0f, 0.0f, true);
        theirs.stream_rocks(0.0f, 0.0f, 0.0f, true);
        theirs.settle_on_ground(0.0f, true);
        theirs.stream_trees(0.0f, 0.0f, 0.0f, true);
        s->stream(true);
        std::map<uint32_t, float> host_trees;
        for (const TreeInstance& t : s->world.tree_field().standing()) host_trees[t.id] = t.y;
        size_t off = 0, sunk = 0, both = 0;
        for (const TreeInstance& t : theirs.tree_field().standing()) {
            const auto it = host_trees.find(t.id);
            if (it == host_trees.end()) { ++off; continue; }
            ++both;
            off += std::fabs(it->second - t.y) < 0.01f ? 0 : 1;
            sunk += std::fabs(t.y - theirs.ground().height(t.x, t.z)) > 1.0f ? 1 : 0;
        }
        std::snprintf(line, sizeof line, "... with its clock %.2f s behind, the same weather, and the same %zu trees standing (%zu of them moved by digging)", late, both, sunk);
        check(std::fabs(late) < 0.5 && std::fabs(wa.storm - wb.storm) < 0.01f && wa.wind_speed > 0.0f && std::fabs(wa.wind_speed - wb.wind_speed) < 0.05f && off == 0 && both > 100, line);
        part(2);
        part(3);
        s->people.resize(2);
    }

    // --- joining a world that will not keep still, on a thin line ---
    {
        s->link.rough(0.15f, 0.02f);
        s->feed.rate = 12.0f * 1024.0f;
        const uint64_t was = s->feed.tally.dig_as_bricks;
        somebody(3, 0.0f);
        listen = true;
        join(3);
        int n = 0;
        while (!friends[3]->mirror.whole() && n < 60 * 120) {
            if (n % 20 == 0) s->world.dig(home[0] + 1.5f + 0.25f * float(n / 20 % 40), ground(home[0] + 1.5f, home[1] - 9.0f), home[1] - 9.0f, 1.0f, -4.0f, 1);
            if (n % 45 == 0) for (const engine::build::Placed& q : s->builds.pieces()) if (!q.world && q.health > 40.0f) { S.take_blow(q.id, 1.0f); break; }
            step(1);
            ++n;
        }
        listen = false;
        s->feed.rate = 128.0f * 1024.0f;
        const bool ready = friends[3]->mirror.ready();
        quiet();
        const bool ok = same(3, "");
        const std::string how = line;
        std::snprintf(line, sizeof line, "joining takes %.1f s at 12 KB/s while the ground is dug under it (%llu digs went as bricks), and nothing is missed or done twice%s", double(n) * kStep,
                      static_cast<unsigned long long>(s->feed.tally.dig_as_bricks - was), how.c_str());
        check(ok && ready && n > 60 && n < 60 * 120 && s->feed.tally.dig_as_bricks > was, line);
        // Nearest first: the first time each thing was told of.
        std::set<std::pair<int, uint64_t> > seen;
        std::vector<float> far_off;
        size_t before_ready = 0;
        bool past = false;
        for (const Event& e : heard) {
            if (e.tell == Tell::Ready) past = true;
            if (e.tell != Tell::Thing || e.what == What::Drop || !seen.insert(std::make_pair(int(e.what), e.key)).second) continue;
            float at[2];
            if (!place_of(s->stores(), e.what, e.key, at)) continue;
            far_off.push_back(std::hypot(at[0] - home[0], at[1] - home[1]));
            before_ready += past ? 0 : 1;
        }
        size_t back = 0;
        for (size_t i = 1; i < far_off.size(); ++i) back += far_off[i] + 20.0f < far_off[i - 1] ? 1 : 0;
        std::snprintf(line, sizeof line, "the nearest first: %zu things from %.0f to %.0f m, %zu out of turn; ready to begin after %zu of them", far_off.size(),
                      double(far_off.empty() ? 0.0f : far_off.front()), double(far_off.empty() ? 0.0f : far_off.back()), back, before_ready);
        check(far_off.size() > 40 && far_off.back() > 100.0f && back <= far_off.size() / 20 && before_ready > 0 && before_ready < far_off.size(), line);
        heard.clear();
    }

    // --- by how far off ---
    s->link.rough(0.0f, 0.0f);
    {
        Friend& f = *friends[3];
        // The same wall struck sixty times in three seconds, near and far.
        const uint32_t by = place(wall_t, home[0] + 20.0f, home[1] + 30.0f), off = place(wall_t, home[0] + 600.0f, home[1]);
        quiet();
        auto hammer = [&](uint32_t id) {
            heard.clear();
            listen = true;
            for (int i = 0; i < 60; ++i) { S.take_blow(id, 1.0f); step(3); }
            step(90);
            listen = false;
            return std::count_if(heard.begin(), heard.end(), [&](const Event& e) { return e.tell == Tell::Thing && e.what == What::Piece && e.key == id; });
        };
        const std::ptrdiff_t near_by = hammer(by), far_off = hammer(off);
        std::snprintf(line, sizeof line, "a wall struck 60 times in 3 s is told of %d times twenty metres off and %d times six hundred", int(near_by), int(far_off));
        check(near_by > 40 && far_off >= 2 && far_off <= 5 && f.builds.find(off) && f.builds.find(off)->health == s->builds.find(off)->health, line);
        // A drop is told of within sight, and forgotten past it.
        const float at[3] = {home[0] + 300.0f, ground(home[0] + 300.0f, home[1]) + 0.5f, home[1]};
        const uint32_t drop = s->world.drops().add("stone", 3, at, s->clock.seconds());
        step(30);
        const bool unseen = !f.world.drops().find(drop);
        Person& p = *s->person(3);
        s->stand(p, home[0] + 180.0f, home[1]);
        step(30);
        const bool seen = f.world.drops().find(drop) != nullptr;
        s->stand(p, home[0], home[1]);
        step(90);
        const bool gone = !f.world.drops().find(drop) && s->world.drops().find(drop);
        check(unseen && seen && gone, "a drop three hundred metres off is not told of, coming near it is, and going away it is forgotten");
        s->world.drops().remove(drop);
    }

    // --- what is wrong is found and put right ---
    {
        Friend& f = *friends[3];
        s->feed.marks_every = 0.05f;
        quiet();
        const uint64_t was = s->feed.tally.amiss;
        // On their side: a voxel of a brick, a brick lost, one that never was; a piece
        // hurt, one gone, one too many; a tree, a log, ore, a plant, a drop.
        const engine::BrickKey k0 = f.world.edits().all().begin()->first;
        engine::Brick b = *f.world.edits().find(k0);
        for (int i = 0; i < engine::kBrickVoxels; ++i) if (b.edited[i >> 5] & (1u << (i & 31))) { b.density[i] += 0.0001f; break; }
        const engine::BrickKey k1 = std::next(f.world.edits().all().begin())->first, k2 = {400, 3, 400};
        f.world.put_brick(k0, &b);
        f.world.put_brick(k1, nullptr);
        f.world.put_brick(k2, &b);
        f.builds.damage(f.builds.pieces()[0].id, 0.5f);
        f.builds.remove(f.builds.pieces()[1].id);
        engine::build::Placed extra = f.builds.pieces()[2];
        extra.id = 60000;
        extra.pos[0] += 50.0f;
        f.builds.put(extra);
        std::vector<uint64_t> ids;
        int wrong = 6;
        for (What w : {What::Tree, What::Log, What::Ore, What::Plant, What::Drop}) {
            things(f.stores, w, ids);
            if (ids.empty()) continue;
            take(f.stores, w, *std::min_element(ids.begin(), ids.end()));
            ++wrong;
        }
        size_t n = 0;
        apart(*s, f, s->people[0], n);
        step(60 * 12);
        const uint64_t found = s->feed.tally.amiss - was;
        const bool ok = same(3, "");
        const size_t were = n;
        std::snprintf(line, sizeof line, "%d things put wrong behind its back (%zu differ) are found by the marks (%llu) and put right%s", wrong, were, static_cast<unsigned long long>(found),
                      ok ? "" : (" -- not all: " + apart(*s, f, s->people[0], n)).c_str());
        check(ok && wrong == 11 && were == size_t(wrong) && found == uint64_t(wrong), line);
        // On the host's: a change made where nothing notices it, as by code that forgot.
        engine::build::Placed& q = const_cast<engine::build::Placed&>(s->builds.pieces()[4]);
        q.health -= 3.0f;
        apart(*s, f, s->people[0], n);
        step(60 * 12);
        const uint64_t more = s->feed.tally.amiss - was - found;
        check(n == 1 && more == 1 && same(3, ""), "... and so is a change of the host's that nobody was told of");
        s->feed.marks_every = 1.0f;
    }

    // --- another world under them ---
    {
        const std::string dir = "build/server_test/changes";
        const uint32_t fid = s->world.ground().field_id();
        engine::saves::make_dirs(dir);
        // A little world, saved; a lot done; the little one opened again.
        const bool saved = s->world.save_edits((dir + "/edits.bin").c_str(), err) && s->builds.save((dir + "/structures.bin").c_str(), fid, err) &&
                           s->world.forage().save((dir + "/forage.bin").c_str(), fid, err) && s->world.drops().save((dir + "/drops.bin").c_str(), fid, err) &&
                           s->mining.save((dir + "/mined.bin").c_str(), fid, err) && S.felling.save((dir + "/trees.bin").c_str(), fid, err);
        s->link.rough(0.15f, 0.02f);
        session(-60.0f, nullptr);
        s->link.clear();
        S.felling.clear();
        const bool opened = s->load(dir, err);
        s->feed.restart();
        quiet();
        const bool ok = same(3, "");
        const std::string how = line;
        std::snprintf(line, sizeof line, "the host opens an older save with somebody in the world: they have that one%s%s", how.c_str(), saved && opened ? "" : err.c_str());
        check(saved && opened && ok, line);

        // A character loaded throws out what is on its way, and no store is loaded
        // after it to say everything again. No marks to make it good.
        s->feed.marks_every = 1.0e9f;
        int hit = 0;
        for (const engine::build::Placed& p : std::vector<engine::build::Placed>(s->builds.pieces())) {
            if (hit < 5) { s->builds.damage(p.id, 1.0f); ++hit; }
        }
        for (int i = 0; i < 30 && (s->feed.owed(3) || !s->link.backlog(3)); ++i) step(1);
        const size_t lost = s->link.backlog(3);
        s->link.clear();
        s->feed.restart();
        quiet();
        const bool again = same(3, "");
        const std::string how2 = line;
        std::snprintf(line, sizeof line, "what was on its way thrown out (%zu bytes): it is all told again%s", lost, how2.c_str());
        check(hit > 0 && lost > 0 && again, line);
        s->feed.marks_every = 1.0f;
    }
    part(3);
    s->people.resize(1);
    s->link.rough(0.0f, 0.0f);
    s->link.on_event = arrives;
}

// WHAT MOVES, as somebody else sees it (places.h): creatures fighting, a tree coming
// down, things thrown and people running about, through memory, over a bad line and
// over a worse. How far each is drawn from where the host had it at that moment, that
// nothing goes further in a frame than it can, and that all of it agrees at the end.
void moving_test(const std::function<void(bool, const char*)>& check) {
    using namespace engine::server;
    using engine::Drops;
    using engine::mobs::Mob;
    char line[600];
    std::string err;
    std::unique_ptr<Server> s(new Server);
    if (!s->open(0, err)) { check(false, err.c_str()); return; }
    s->clock.set(12.0 * 3600.0);
    s->world.set_game_time(s->clock.seconds());
    s->world.set_rain(0.0f);
    s->sim.table.spawns.clear();
    s->settle();
    Simulation& S = s->sim;
    const float home[2] = {s->people[0].feet[0], s->people[0].feet[2]};
    for (int id = 2; id <= 3; ++id) {
        Person p;
        p.id = id;
        p.elsewhere = true;
        s->stand(p, home[0] + 4.0f * float(id), home[1]);
        s->people.push_back(p);
    }
    std::map<int, std::unique_ptr<Friend> > friends;
    // Each one's own body, where their machine has it, and where it has been.
    struct Own { Person p; std::vector<std::array<float, 4> > been; bool here = true; };
    std::map<int, Own> own;
    for (const Person& p : s->people) own[p.id].p = p;
    size_t told = 0, short_of = 0, places = 0, disorder = 0;
    std::map<int, uint32_t> ticks;
    std::map<Tracks::Key, size_t> count;                    // places heard by 2, of each
    std::map<int, double> heard_at, longest;                // between one lot of places and the next
    const auto arrives = s->link.on_event;
    s->link.on_event = [&](int id, const Event& e) {
        const auto f = friends.find(id);
        if (e.tell == Tell::Arrived || f == friends.end()) { arrives(id, e); return; }
        Message m, back;
        m.kind = Kind::Events;
        m.first = 1;
        m.events.assign(1, e);
        std::vector<uint8_t> b;
        ++told;
        if (!encode(m, b) || !decode(b.data(), b.size(), back) || !all_of_it(e, back.events[0])) ++short_of;
        f->second->mirror.hear(e);
    };
    const auto up = s->link.on_places;
    s->link.on_places = [&](int id, bool from_them, const Places& p) {
        for (const Place& q : p.all) {
            Message m, back;
            m.kind = Kind::Places;
            m.places.tick = 1;
            m.places.all.assign(1, q);
            std::vector<uint8_t> b;
            ++places;
            if (!encode(m, b) || !decode(b.data(), b.size(), back) || !all_of_it(q, back.places.all[0])) ++short_of;
            if (!from_them && id == 2) ++count[Tracks::Key(int(q.of), q.key)];
        }
        if (from_them) { up(id, from_them, p); return; }
        disorder += p.tick < ticks[id] ? 1 : 0;
        ticks[id] = p.tick;
        if (heard_at.count(id)) longest[id] = (std::max)(longest[id], s->t - heard_at[id]);
        heard_at[id] = s->t;
        friends[id]->mirror.hear(p);
    };
    auto join = [&](int id) {
        std::unique_ptr<Friend> f(new Friend);
        if (!f->open(*s, id, err)) { check(false, err.c_str()); return false; }
        friends[id] = std::move(f);
        s->feed.join(id);
        return true;
    };
    auto far = [](const float a[3], const float b[3]) { return std::hypot(std::hypot(a[0] - b[0], a[1] - b[1]), a[2] - b[2]); };
    // Of people, by the way they went: which moment of theirs is drawn is not known here.
    struct Seen { float off = 0.0f, step = 0.0f, behind = 0.0f, blow = 0.0f; size_t looks = 0, missing = 0, blows = 0, blow_lost = 0; } seen;
    std::map<std::pair<int, int>, std::array<float, 3> > was;
    std::map<uint64_t, std::vector<double> > lands;         // the host's blows, each by when it lands
    std::map<std::pair<int, uint64_t>, double> blow_seen;
    std::function<void(int, Own&)> walk;                    // moves somebody a step
    bool watch = false;
    auto step = [&](int n) {
        for (int i = 0; i < n; ++i) {
            for (auto& o : own) {
                if (walk) walk(o.first, o.second);
                Person& p = o.second.p;
                o.second.been.push_back({{p.feet[0], p.feet[1], p.feet[2], p.speed}});
                if (o.first == 1) s->people[0] = p;
                else if (friends.count(o.first)) friends[o.first]->mirror.me(Server::body(p));
            }
            s->step(kStep);
            own[1].p.blows = s->people[0].blows;
            for (const Mob& m : S.creatures.live()) {
                float left = 0.0f;
                int at = 0;
                if (!S.combat.blow(m.id, left, at) || left <= 0.0f) continue;
                const double when = s->feed.stamp(What::Creature) + double(left);
                std::vector<double>& l = lands[m.serial];
                if (l.empty() || std::fabs(l.back() - when) > 0.05) l.push_back(when);
            }
            for (auto& f : friends) {
                f.second->watch.note(s->stores(), s->feed);
                f.second->mirror.update(float(kStep));
                if (!watch) continue;
                const Tracks& t = f.second->mirror.tracks;
                f.second->watch.at(t, s->feed.time(), float(kStep));
                for (const Tracks::Key& k : t.all()) {
                    Tracks::Seen q;
                    if (k.first != int(Place::Of::Creature) || !t.drawn(Place::Of::Creature, k.second, q) || !q.p.blow || q.p.lands <= 0.0f || q.p.lands > 0.3f) continue;
                    double best = 1.0e9;
                    for (double when : lands[k.second]) best = (std::min)(best, std::fabs(when - (q.at + double(q.p.lands))));
                    seen.blow = (std::max)(seen.blow, float(best));
                    double& last = blow_seen[std::make_pair(f.first, k.second)];
                    if (std::fabs(last - (q.at + double(q.p.lands))) > 0.3) ++seen.blows;
                    last = q.at + double(q.p.lands);
                }
                for (const auto& o : own) {
                    if (o.first == f.first) continue;
                    const std::pair<int, int> who(f.first, o.first);
                    Tracks::Seen q;
                    if (!t.drawn(Place::Of::Person, uint64_t(o.first), q)) { ++seen.missing; was.erase(who); continue; }
                    ++seen.looks;
                    float off = 1.0e9f, speed = 1.0f;
                    size_t at = 0;
                    const auto& been = o.second.been;
                    // Three seconds back: one who stopped, every word of which was lost, stands where
                    // they were last heard of till it is said again, a second after.
                    const size_t from = been.size() > 180 ? been.size() - 180 : 0;
                    for (size_t k = from; k < been.size(); ++k) {
                        const float d = far(been[k].data(), q.p.pos);
                        if (d < off + 1.0e-4f) { off = (std::min)(off, d); at = k; }
                        speed = (std::max)(speed, been[k][3]);
                    }
                    seen.off = (std::max)(seen.off, off);
                    if (o.second.p.speed > 1.0f) seen.behind = (std::max)(seen.behind, float(been.size() - 1 - at) * float(kStep));
                    const auto w = was.find(who);
                    if (w != was.end() && !q.cut) seen.step = (std::max)(seen.step, (far(w->second.data(), q.p.pos) - 0.012f) / (speed * float(kStep)));
                    was[who] = {{q.p.pos[0], q.p.pos[1], q.p.pos[2]}};
                }
            }
        }
    };
    // Round and round, one of them stopping for three seconds in every six.
    auto about = [&](int id, Own& o) {
        Person& p = o.p;
        const float r = 4.0f + 3.0f * float(id), v = id == 3 && std::fmod(s->t, 6.0) < 3.0 ? 0.0f : 2.0f + float(id);
        static std::map<int, float> turn;
        float& a = turn[id];
        a += v / r * float(kStep);
        p.speed = v;
        p.yaw = a + 1.5707963f;
        const float x = home[0] + r * std::sin(a), z = home[1] + r * std::cos(a);
        p.feet[0] = x;
        p.feet[2] = z;
        p.feet[1] = s->world.ground_below(x, z, s->world.ground().height(x, z) + 2.0f);
    };
    auto put = [&](const char* kind, float dx, float dz, float health) {
        const float x = home[0] + dx, z = home[1] + dz;
        const float at[3] = {x, s->world.ground_below(x, z, s->world.ground().height(x, z) + 2.0f), z};
        const uint32_t id = S.creatures.spawn_at(S.table.find(kind), at, 0.0f, s->clock.seconds());
        S.creatures.find_live(id)->health = health;
        return id;
    };
    if (!join(2) || !join(3)) return;
    walk = about;
    // Nothing heard of somebody for three seconds: they stand where they were, put nowhere,
    // and are put where they are once when there is word again.
    {
        Tracks t;
        Place p;
        p.of = Place::Of::Person;
        p.key = 9;
        size_t waiting = 0, after = 0, gone = 0;
        double when = 0.0;
        for (int i = 0; i < 60 * 8; ++i) {
            when += kStep;
            const bool silent = when > 2.0 && when < 5.0;
            p.pos[0] = float(4.0 * when);
            if (i % 3 == 0 && !silent) {
                Places all;
                all.when = when;
                all.all.push_back(p);
                t.hear(all);
            }
            t.update(float(kStep));
            Tracks::Seen q;
            if (!t.drawn(Place::Of::Person, 9, q)) { gone += when > 1.0 ? 1 : 0; continue; }
            if (when > 1.0) (when < 5.0 ? waiting : after) += q.cut ? 1 : 0;
        }
        std::snprintf(line, sizeof line, "somebody not heard of for three seconds is put nowhere while they wait (%zu), and once when they are heard of (%zu)", waiting, after);
        check(waiting == 0 && after == 1 && gone == 0, line);
        // They die, and word of it comes a second and a half later: they are seen to have.
        const double died_at = when;
        for (int i = 0; i < 90; ++i) t.update(float(kStep));
        t.gone(Place::Of::Person, 9, died_at, true);
        size_t dead = 0, still_there = 0;
        for (int i = 0; i < 120; ++i) {
            t.update(float(kStep));
            Tracks::Seen q;
            dead += t.died(Place::Of::Person, 9) ? 1 : 0;
            still_there += t.drawn(Place::Of::Person, 9, q) ? 1 : 0;
        }
        std::snprintf(line, sizeof line, "a death heard of a second and a half late is seen to be one (%zu frames of it, %zu still there), and then forgotten", dead, still_there);
        check(dead > 30 && dead < 90 && still_there == 0 && t.all().empty(), line);
    }

    // A host whose game stands for half a second, and whose clock is that far behind ever
    // after: two seconds later what moves is drawn as evenly as it was before.
    {
        Tracks t;
        Place p;
        p.of = Place::Of::Person;
        p.key = 9;
        size_t before = 0, after = 0;
        double now = 0.0, theirs = 0.0;
        float was_x = 0.0f;
        for (int i = 0; i < 60 * 16; ++i) {
            now += kStep;
            const bool stands = now > 4.0 && now < 4.5;
            if (!stands) theirs += kStep;
            p.pos[0] = float(4.0 * theirs);
            if (i % 4 == 0 && !stands) {
                Places all;
                all.when = theirs;
                all.all.push_back(p);
                t.hear(all);
            }
            t.update(float(kStep));
            Tracks::Seen q;
            if (!t.drawn(Place::Of::Person, 9, q)) continue;
            const float v = (q.p.pos[0] - was_x) / float(kStep);
            was_x = q.p.pos[0];
            if (now > 1.0 && (now < 4.0 || now > 7.5) && std::fabs(v - 4.0f) > 2.0f) ++(now < 4.0 ? before : after);
        }
        std::snprintf(line, sizeof line, "half a second in which the host's game stands is over three seconds later: %zu uneven frames before it, %zu after", before, after);
        check(before == 0 && after == 0, line);
    }

    // --- the same quarter of a minute over each line ---
    const struct { const char* name; float ping, loss, behind; } lines[] = {
        {"through memory", 0.0f, 0.0f, 0.25f}, {"at 150 ms and 2% loss", 0.15f, 0.02f, 0.45f}, {"at 150 ms and 30% loss", 0.15f, 0.30f, 1.0f}};
    for (const auto& L : lines) {
        s->link.rough(L.ping, L.loss);
        step(180);                                          // the clocks find each other
        for (auto& f : friends) { f.second->watch = Watch(); f.second->mirror.tracks.tally = Tracks::Tally(); }
        seen = Seen();
        was.clear();
        watch = true;
        const uint32_t satyr = put("satyr", 13.0f, 3.0f, 500.0f), other = put("satyr", -12.0f, 6.0f, 500.0f);
        for (int k = 0; k < 3; ++k) put("amalthea", 16.0f + 2.0f * float(k), -14.0f, 20.0f);
        const uint64_t serial = S.creatures.find_live(satyr)->serial;
        TreeInstance tree;
        float near_by = 30.0f;
        for (const TreeInstance& t : s->world.tree_field().standing()) {
            const float d = std::hypot(t.x - home[0], t.z - home[1]);
            if (d > 4.0f && d < near_by && t.height > 8.0f) { near_by = d; tree = t; }
        }
        const bool falls = near_by < 30.0f;
        for (int i = 0; i < 60 * 15; ++i) {
            if (i == 120 && falls)
                for (int k = 0; k < 40 && !s->world.tree_field().is_felled(tree.id); ++k) {
                    engine::TreeFelling::WoodShape w;
                    w.key = tree.id;
                    S.felling.chop_wood(w, float(s->t), 15.0f, nullptr, 0);
                }
            if (i % 100 == 50) {
                const float at[3] = {home[0] + 1.0f, s->people[0].feet[1] + 2.0f, home[1]}, v[3] = {3.0f, 6.0f, float(i % 7) - 3.0f}, spin[3] = {3, 1, 2};
                s->world.drops().throw_out("raw_mutton", 1, at, v, spin, s->clock.seconds());
            }
            step(1);
        }
        Watch::Look w;
        uint64_t stalls = 0;
        for (auto& f : friends) {
            const Watch::Look& q = f.second->watch.look;
            if (q.off > w.off) { w.off = q.off; w.what = q.what; }
            if (q.share > w.share) { w.share = q.share; w.share_off = q.share_off; w.share_speed = q.share_speed; }
            for (int k = 0; k < 3; ++k) w.of[k] = (std::max)(w.of[k], q.of[k]);
            w.looks += q.looks;
            w.off_sum += q.off_sum;
            w.cuts += q.cuts;
            w.step = (std::max)(w.step, q.step);
            w.behind = (std::max)(w.behind, q.behind);
            stalls += f.second->mirror.tracks.tally.stalls;
        }
        std::snprintf(line, sizeof line, "%s: %zu looks at what moves, creatures within %.3f m of where the host had them then, logs %.3f, things thrown %.3f (%.4f in the mean; the worst %s)", L.name, w.looks,
                      double(w.of[0]), double(w.of[1]), double(w.of[2]), w.off_sum / double((std::max)(size_t(1), w.looks)), w.what.c_str());
        check(falls && w.looks > 10000 && w.off_sum / double(w.looks) < 0.01, line);
        // What turns or bounces between two places cuts the corner, and by more where some
        // between them were lost: by so much, and no more.
        std::snprintf(line, sizeof line, "... which is no more than comes of hearing only that often of it, at the speed it went (%.2f of that at most: %.3f m at %.1f m/s)", double(w.share),
                      double(w.share_off), double(w.share_speed));
        check(w.share < 1.0f, line);
        std::snprintf(line, sizeof line, "... %.2f s ago at most, in no frame going further than %.2f times as fast as it went (%llu waits for word, %zu put there)", double(w.behind),
                      double(w.step), static_cast<unsigned long long>(stalls), w.cuts);
        check(w.behind < L.behind && w.step < 1.6f && w.cuts == 0, line);
        std::snprintf(line, sizeof line, "... people: never off the way they went by over %.3f m, %.2f s ago at most, %.2f times as fast at most, not there in %zu looks of %zu", double(seen.off),
                      double(seen.behind), double(seen.step), seen.missing, seen.looks);
        check(seen.looks > 3000 && seen.off < 0.10f + 0.9f * L.loss && seen.step < 1.6f && seen.missing == 0 && seen.behind < 2.2f * L.behind, line);
        std::snprintf(line, sizeof line, "... %zu blows seen coming, each to land when it did, to %.3f s", seen.blows, double(seen.blow));
        check(seen.blows >= 6 && seen.blow < 0.03f, line);

        // One dies: it is drawn to where it died, or to the last place that came, and then
        // it is not there; and they know that it died.
        {
            const Mob* m = S.creatures.find_live(satyr);
            Simulation::Strike b;
            b.id = satyr;
            b.damage = 1.0e6f;
            const float end[3] = {m->pos[0], m->pos[1], m->pos[2]};
            // Running, it is last heard of as many twentieths of a second short of there as were
            // lost in a row: three, or eight of them at 30%.
            const float run_on = L.loss <= 0.0f ? 0.0f : S.table.kinds[size_t(m->kind)].run_speed * kPace[0] * (L.loss > 0.1f ? 8.0f : 3.0f);
            S.strike(b);
            const double when = s->feed.time();
            bool last_there = true, ok = true, knew = false, kind = true;
            float gone_after = -1.0f, off = 9.0f;
            for (int i = 0; i < 300; ++i) {
                step(1);
                const Tracks& t = friends[2]->mirror.tracks;
                Tracks::Seen q;
                const bool there = t.drawn(Place::Of::Creature, serial, q);
                if (there) { off = far(end, q.p.pos); kind = kind && friends[2]->mirror.creature(serial); }
                if (!there && last_there) gone_after = float(s->feed.time() - when);
                ok = ok && (last_there || !there);          // it does not come back
                last_there = there;
                knew = knew || t.died(Place::Of::Creature, serial);
            }
            std::snprintf(line, sizeof line, "... one dies, and is drawn until %.2f s after, to %.2f m from where: told that it died%s", double(gone_after), double(off), kind ? "" : " (but not what it was)");
            check(ok && knew && kind && gone_after > 0.05f && gone_after < 0.3f + 2.0f * L.behind && off < 0.35f + run_on && !friends[2]->mirror.creature(serial), line);
        }
        // One catches fire: they see it burn, and its health go, and that it is over.
        {
            const float burns[engine::kConditions] = {0.0f, 1.0e4f};
            const uint64_t who = S.creatures.find_live(other)->serial;
            S.afflict(*S.creatures.find_live(other), burns, 1.0f, 1);
            const float whole = S.creatures.find_live(other)->health;
            const uint64_t words = s->feed.tally.things;
            int burning = 0, wrong = 0;
            float late = 0.0f, lost = 0.0f;
            for (int i = 0; i < 60 * 8; ++i) {
                step(1);
                const Mob *m = S.creatures.find_live(other), *q = friends[2]->creatures.by_serial(who);
                if (!m || !q) { ++wrong; continue; }
                const auto a = S.afflicted.find(m->id), b = friends[2]->suffering.find(m->id);
                const bool on = a != S.afflicted.end() && a->second.a.on(engine::kBurning), seen_on = b != friends[2]->suffering.end() && b->second.a.on(engine::kBurning);
                burning += on ? 1 : 0;
                late += on != seen_on ? float(kStep) : 0.0f;
                lost = (std::max)(lost, std::fabs(q->health - m->health) / (std::max)(1.0f, whole - m->health + 5.0f));
            }
            const float left = S.creatures.find_live(other)->health, theirs = friends[2]->creatures.by_serial(who)->health;
            std::snprintf(line, sizeof line, "... one burns for %.1f s and they see it burn (%.2f s out in all), its health with it (%.1f of %.1f), in %llu words", double(burning) * kStep, double(late),
                          double(theirs), double(left), static_cast<unsigned long long>(s->feed.tally.things - words));
            check(wrong == 0 && burning > 60 && late < 1.0f + 4.0f * L.loss && left < whole - 1.0f && theirs == left, line);
        }
        // How long word of it may take, in steps. At 30% a message is lost several times
        // running now and then: 6 of 1,500 came after more than 90, the last after 188.
        const int kArrives = 900;
        // One is put somewhere else, thirty metres off: there, and never between.
        {
            Mob* m = S.creatures.find_live(other);
            const uint64_t who = m->serial;
            const float a[3] = {m->pos[0], m->pos[1], m->pos[2]};
            S.creatures.find_live(other)->pos[0] += a[0] > home[0] ? -30.0f : 30.0f;
            float x = m->pos[0];
            m->pos[1] = s->world.ground_below(x, a[2], s->world.ground().height(x, a[2]) + 2.0f);
            const float b[3] = {x, m->pos[1], a[2]};
            S.loco.clear();                                 // its body with it
            float between = 0.0f;
            bool there = false;
            for (int i = 0; i < 90 || (!there && i < kArrives); ++i) {
                step(1);
                Tracks::Seen q;
                if (!friends[3]->mirror.tracks.drawn(Place::Of::Creature, who, q)) continue;
                const float da = std::hypot(q.p.pos[0] - a[0], q.p.pos[2] - a[2]), db = std::hypot(q.p.pos[0] - b[0], q.p.pos[2] - b[2]);
                between = (std::max)(between, (std::min)(da, db));
                there = there || db < 6.0f;
            }
            std::snprintf(line, sizeof line, "... one put thirty metres off is there without crossing (never over %.1f m from both)", double(between));
            check(there && between < 9.0f, line);
        }
        // A drop's number given to another, lying elsewhere: no more does that cross.
        {
            Drops& D = s->world.drops();
            const float a[3] = {home[0] - 3.0f, s->people[0].feet[1], home[1] - 3.0f};
            const uint32_t id = D.add("stone", 1, a, s->clock.seconds());
            step(120);
            Drops::Drop d = *D.find(id);
            const float x = d.pos[0];
            d.pos[0] += 12.0f;
            D.put(d);
            float between = 0.0f;
            bool there = false;
            for (int i = 0; i < 90 || (!there && i < kArrives); ++i) {
                step(1);
                Tracks::Seen q;
                if (!friends[3]->mirror.tracks.drawn(Place::Of::Drop, id, q)) continue;
                const float g = std::fabs(q.p.pos[0] - x);
                between = (std::max)(between, (std::min)(g, std::fabs(12.0f - g)));
                there = there || g > 11.9f;
            }
            std::snprintf(line, sizeof line, "... and a drop that lies elsewhere under the same number is there without crossing (%.2f m)", double(between));
            check(there && between < 0.1f, line);
            // Another world opened, and that number in the air there.
            d.pos[0] = x;
            d.flying = true;
            D.put(d);
            s->feed.restart();
            between = 0.0f;
            there = false;
            for (int i = 0; i < 90 || (!there && i < kArrives); ++i) {
                step(1);
                Tracks::Seen q;
                if (!friends[3]->mirror.tracks.drawn(Place::Of::Drop, id, q)) continue;
                const float g = std::fabs(q.p.pos[0] - x);
                between = (std::max)(between, (std::min)(g, std::fabs(12.0f - g)));
                there = there || g < 0.1f;
            }
            std::snprintf(line, sizeof line, "... nor one on its way in another world the host has opened (%.2f m)", double(between));
            check(there && between < 0.1f, line);
            D.remove(id);
        }
        // Then all is let lie, and is the same: what they were last told on its way is
        // where it lies.
        walk = [&](int, Own& o) { o.p.speed = 0.0f; };
        watch = false;
        step(60 * 14);
        size_t n = 0, rest = 0, exact = 0, wrong_way = 0;
        std::string how;
        for (int i = 0; i < 8; ++i) {
            how.clear();
            n = 0;
            for (auto& f : friends) { size_t k = 0; how += apart(*s, *f.second, s->people[0], k); n += k; }
            if (n == 0) break;
            step(25);
        }
        for (auto& f : friends) {
            const Stores h = s->stores();
            for (What k : {What::Creature, What::Log, What::Drop}) {
                std::vector<uint64_t> ids;
                things(h, k, ids);
                for (uint64_t id : ids) {
                    Place p;
                    bool moving = false;
                    Tracks::Seen q;
                    if (!place_now(h, k, id, p, moving) || moving || std::hypot(p.pos[0] - home[0], p.pos[2] - home[1]) > 150.0f) continue;
                    ++rest;
                    if (!f.second->mirror.tracks.drawn(place_of_kind(k), id, q)) { ++wrong_way; continue; }
                    if (far(q.p.pos, p.pos) == 0.0f) ++exact;
                    else how += std::string(what_name(k)) + " " + std::to_string(id) + " is " + std::to_string(far(q.p.pos, p.pos)) + " m out; ";
                }
            }
        }
        std::snprintf(line, sizeof line, "... at the end both have the host's world, creatures and all%s", (n ? ": " + std::to_string(n) + " things differ -- " + how : std::string()).c_str());
        check(n == 0, line);
        std::snprintf(line, sizeof line, "... and of %zu things that lie still every one is drawn exactly where the host has it (%zu) %s", rest, exact, n ? "" : how.c_str());
        check(rest >= 6 && exact == rest && wrong_way == 0, line);
        for (const Mob& m : std::vector<Mob>(S.creatures.live())) S.creatures.remove(m.id);
        walk = about;
        step(60);
    }
    // Four times the ping, and one in a few overtakes another.
    s->link.rough(0.6f, 0.05f);
    step(600);
    std::snprintf(line, sizeof line, "nothing said to them is lost in its bytes (%zu events, %zu places), and none is heard after a newer (%llu came late and were thrown away)", told, places,
                  static_cast<unsigned long long>(s->link.tally.stale));
    check(short_of == 0 && disorder == 0 && s->link.tally.stale > 0 && s->link.tally.bad == 0, line);

    // --- neither line waits for the other: a great hole is on its way ---
    s->link.rough(0.15f, 0.05f);
    step(300);
    longest.clear();
    heard_at.clear();
    {
        const uint32_t who = put("satyr", 13.0f, 3.0f, 500.0f);
        step(60);
        const float x = home[0] + 60.0f, z = home[1];
        s->feed.leave(3);
        s->link.forget(3);
        friends.erase(3);
        s->world.dig(x, s->world.ground().height(x, z), z, 14.0f, -4.0f, 1);
        s->feed.rate = 40.0f * 1024.0f;
        if (!join(3)) return;
        longest.clear();
        heard_at.clear();
        size_t busy = 0;
        int i = 0;
        for (; i < 60 * 60 && !friends[3]->mirror.whole(); ++i) { step(1); busy += s->link.backlog(3) > 0 ? 1 : 0; }
        std::snprintf(line, sizeof line, "while the world is still coming to somebody new (%.1f s of it), they hear where things are every %.2f s at worst", double(i) * kStep, longest[3]);
        check(i > 120 && busy > 60 && friends[3]->mirror.whole() && longest[3] < 0.4, line);
        s->feed.rate = 128.0f * 1024.0f;
        S.creatures.remove(who);
    }

    // --- people: what is absurd ---
    s->link.rough(0.15f, 0.02f);
    step(120);
    {
        const uint64_t absurd = s->feed.bodies.tally.absurd;
        const float at[3] = {own[2].p.feet[0], own[2].p.feet[1], own[2].p.feet[2]};
        float moved = 0.0f;
        walk = [&](int id, Own& o) { if (id == 2) { o.p.speed = 0.0f; o.p.feet[0] = at[0] + 300.0f; } else about(id, o); };
        for (int i = 0; i < 120; ++i) { step(1); moved = (std::max)(moved, std::fabs(s->person(2)->feet[0] - at[0])); }
        std::snprintf(line, sizeof line, "somebody who says they are three hundred metres off in a moment is not believed (%llu times; %.1f m)", static_cast<unsigned long long>(s->feed.bodies.tally.absurd - absurd), double(moved));
        check(s->feed.bodies.tally.absurd > absurd + 4 && moved < 4.0f, line);
        s->feed.bodies.let_jump(2);
        float between = 0.0f;
        bool there = false;
        for (int i = 0; i < 300; ++i) {
            step(1);
            Tracks::Seen q;
            if (!friends[3]->mirror.tracks.drawn(Place::Of::Person, 2, q)) continue;
            const float d = std::fabs(q.p.pos[0] - at[0]);
            between = (std::max)(between, (std::min)(d, std::fabs(300.0f - d)));
            there = there || d > 299.0f;
        }
        std::snprintf(line, sizeof line, "... unless the host knows of it, and then they are there without crossing (%.1f m from both at most)", double(between));
        check(there && between < 4.0f && s->person(2)->feet[0] > at[0] + 299.0f, line);
        // Somebody else's body is not theirs to move.
        Places p;
        p.when = 1.0;
        Place q = Server::body(own[1].p);
        q.pos[0] += 1.0f;
        as_sent(q);
        p.all.push_back(q);
        const uint64_t was_absurd = s->feed.bodies.tally.absurd;
        for (int i = 0; i < 6; ++i) { p.when += 0.1; s->link.cast(2, true, p); step(6); }      // one alone may be lost
        engine::server::Place b;
        double when = 0.0;
        check(s->feed.bodies.tally.absurd > was_absurd && !s->feed.bodies.at(1, b, when), "nobody can say where somebody else is");
        // They leave, and are not there.
        own.erase(2);
        s->feed.leave(2);
        s->link.forget(2);
        friends.erase(2);
        s->people.erase(s->people.begin() + 1);
        walk = about;
        step(60 * 11);
        Tracks::Seen z;
        check(!friends[3]->mirror.tracks.drawn(Place::Of::Person, 2, z) && friends[3]->mirror.tracks.drawn(Place::Of::Person, 1, z), "one who has left is gone from the others, and one who has not is not");
    }

    // --- how often, by how far off ---
    {
        s->link.rough(0.0f, 0.0f);
        walk = [&](int, Own& o) { o.p.speed = 0.0f; };
        Person p;
        p.id = 2;
        p.elsewhere = true;
        s->stand(p, home[0], home[1]);
        s->people.push_back(p);
        own[2].p = p;
        for (auto& o : own) { s->stand(o.second.p, home[0] + float(o.first), home[1]); }
        // One of them far off, or there would be nobody awake there.
        s->stand(own[1].p, home[0] + 205.0f, home[1]);
        // Nothing walks or falls but by hand.
        S.loco.clear();
        S.loco.set(&S.table, &S.nav, nullptr, s->world.ground().table().sea_level);
        S.loco.held = [](uint32_t) { return true; };
        if (!join(2)) return;
        const float away[5] = {20.0f, 70.0f, 110.0f, 210.0f, 25.0f};
        uint32_t ids[5];
        uint64_t serials[5];
        for (int k = 0; k < 5; ++k) {
            ids[k] = put("hermit", k == 4 ? -away[k] : away[k], 0.0f, 100.0f);
            serials[k] = S.creatures.find_live(ids[k])->serial;
        }
        step(120);
        count.clear();
        for (int i = 0; i < 600; ++i) {
            // Driven along by hand, all but the last.
            for (int k = 0; k < 4; ++k) if (Mob* m = S.creatures.find_live(ids[k])) m->pos[0] += (i / 60 % 2 ? -1.0f : 1.0f) * 2.0f * float(kStep);
            step(1);
        }
        float rate[5];
        for (int k = 0; k < 5; ++k) rate[k] = float(count[Tracks::Key(int(Place::Of::Creature), serials[k])]) / 10.0f;
        const float still = float(count[Tracks::Key(int(Place::Of::Person), 1)]) / 10.0f;
        std::snprintf(line, sizeof line, "of one 20 m off they hear %.1f times a second, 70 m %.1f, 110 m %.1f, 210 m %.1f; of one standing %.1f, and of a person standing %.1f", double(rate[0]),
                      double(rate[1]), double(rate[2]), double(rate[3]), double(rate[4]), double(still));
        const bool awake = S.creatures.find_live(ids[3]) != nullptr;
        check(awake && rate[0] > 18.0f && rate[1] > 8.5f && rate[1] < 11.0f && rate[2] > 4.3f && rate[2] < 5.5f && rate[3] == 0.0f && rate[4] == 0.0f && still > 0.7f && still < 1.3f, line);

        // Too many for the line: nobody is left out, and the nearest are heard of most.
        std::vector<uint64_t> many;
        std::vector<uint32_t> many_ids;
        for (int k = 0; k < 120; ++k) {
            const uint32_t id = put("hermit", 5.0f + 0.3f * float(k), 30.0f * std::sin(float(k)), 100.0f);
            many_ids.push_back(id);
            many.push_back(S.creatures.find_live(id)->serial);
        }
        step(60);
        count.clear();
        s->feed.places_rate = 8.0f * 1024.0f;
        const uint64_t bytes = s->link.tally.places, held = s->feed.tally.held_back;
        s->link.rough(0.05f, 0.0f);
        for (int i = 0; i < 600; ++i) {
            for (uint32_t id : many_ids) if (Mob* m = S.creatures.find_live(id)) m->pos[0] += (i / 60 % 2 ? -1.0f : 1.0f) * 2.0f * float(kStep);
            step(1);
        }
        size_t least = 1000000, most = 0;
        for (uint64_t k : many) { const size_t c = count[Tracks::Key(int(Place::Of::Creature), k)]; least = (std::min)(least, c); most = (std::max)(most, c); }
        // Both of them hear it.
        const double kb = double(s->link.tally.places - bytes) / 10.0 / 1024.0 / 2.0;
        std::snprintf(line, sizeof line, "a hundred and twenty of them on a line of 8 KB/s: %.1f KB/s of places, each heard of %.1f to %.1f times a second", kb, double(least) / 10.0, double(most) / 10.0);
        check(s->feed.tally.held_back > held && kb < 10.5 && least >= 15 && most <= 200, line);
        s->feed.places_rate = 24.0f * 1024.0f;
    }
    s->link.rough(0.0f, 0.0f);
}

// WHAT IT COSTS: a minute of ordinary play, two people at work within sight of each
// other, and what the line to one of them carries. Then joining what they made.
// WHAT IS DRAWN of a copy (server/picture.h), held against the host's own world as it was
// at the moment that is drawn: nothing missing between one thing and what it became, every
// blow, flinch and stagger seen once, a death leaving one body, its loot and its bursting
// together; and somebody's own dig seen at once and put right.
void picture_test(const std::function<void(bool, const char*)>& check) {
    using namespace engine::server;
    using engine::Drops;
    using engine::TreeFelling;
    using engine::TreeGpuInstance;
    using engine::mobs::Mob;
    char line[600];
    std::string err;
    std::unique_ptr<Server> s(new Server);
    if (!s->open(0, err)) { check(false, err.c_str()); return; }
    s->clock.set(12.0 * 3600.0);
    s->world.set_game_time(s->clock.seconds());
    s->world.set_rain(0.0f);
    s->sim.table.spawns.clear();
    s->settle();
    Simulation& S = s->sim;
    S.watched = true;                                       // nobody here has a body of it
    const float home[2] = {s->people[0].feet[0], s->people[0].feet[2]};
    Person two;
    two.id = 2;
    two.elsewhere = true;
    s->stand(two, home[0] + 6.0f, home[1]);
    s->people.push_back(two);
    Friend f;
    if (!f.open(*s, 2, err)) { check(false, err.c_str()); return; }
    Picture pic;
    pic.init(f.stores, f.mirror);
    pic.drops.set_tuning(s->items.drops);
    const auto arrives = s->link.on_event;
    s->link.on_event = [&](int id, const Event& e) { if (id == 2) f.mirror.hear(e); else arrives(id, e); };
    const auto up = s->link.on_places;
    s->link.on_places = [&](int id, bool from_them, const Places& p) { if (from_them) up(id, from_them, p); else if (id == 2) f.mirror.hear(p); };
    s->feed.join(2);
    std::function<void()> look;
    std::set<uint32_t> used;
    int clock_back = 0;
    double clock_off = 0.0;
    auto step = [&](int n) {
        for (int i = 0; i < n; ++i) {
            const double was[2] = {f.mirror.play_time(), f.mirror.game_time()};
            s->step(kStep);
            f.world.stream_trees(home[0], home[1], 96.0f, false);
            f.mirror.update(float(kStep));
            clock_back += f.mirror.play_time() < was[0] || f.mirror.game_time() < was[1] ? 1 : 0;
            clock_off = (std::max)(clock_off, std::fabs(f.mirror.play_time() - s->world.weather_time()));
            pic.update(float(kStep), float(s->t));
            f.felling.fall_on(pic.falling());
            if (look) look();
        }
    };
    // WHAT FELLED WOOD THROWS UP, here and there: counted by what it is.
    struct Shown { std::map<std::string, int> n; int shakes = 0; };
    Shown thrown, seen_thrown;
    auto counts = [](Shown& to) {
        TreeFelling::Effects e;
        e.burst = [&to](const char* row, const float*, const float*, float, float, int count) { ++to.n[row]; return (std::max)(1, count); };
        e.sound = [&to](const char* id, const float*, float) { ++to.n[id]; };
        e.shake = [&to](uint32_t, float) { ++to.shakes; };
        return e;
    };
    S.felling.set_effects(counts(thrown));
    f.felling.set_effects(counts(seen_thrown));
    // Struck before they came: no news.
    for (const TreeInstance& t : s->world.tree_field().standing()) {
        if (std::hypot(t.x - home[0], t.z - home[1]) < 20.0f) continue;
        TreeFelling::WoodShape w;
        w.key = t.id;
        used.insert(t.id);
        S.felling.chop_wood(w, 0.0f, 1.0f, nullptr, 0);
        break;
    }
    f.world.stream_trees(home[0], home[1], 96.0f, true);
    step(240);
    check(f.mirror.whole(), "somebody has joined, and has it all");
    check(thrown.shakes == 1 && seen_thrown.shakes == 0, "... and no tree shakes for a blow from before they came");
    clock_back = 0;
    clock_off = 0.0;
    auto far = [](const float a[3], const float b[3]) { return std::hypot(std::hypot(a[0] - b[0], a[1] - b[1]), a[2] - b[2]); };
    auto put = [&](const char* kind, float dx, float dz, float health) {
        const float x = home[0] + dx, z = home[1] + dz;
        const float at[3] = {x, s->world.ground_below(x, z, s->world.ground().height(x, z) + 2.0f), z};
        const uint32_t id = S.creatures.spawn_at(S.table.find(kind), at, 0.0f, s->clock.seconds());
        S.creatures.find_live(id)->health = health;
        return id;
    };
    const struct { const char* name; float ping, loss; } lines[] = {{"through memory", 0.0f, 0.0f}, {"at 150 ms and 2% loss", 0.15f, 0.02f}, {"at 150 ms and 20% loss", 0.15f, 0.20f}};
    for (const auto& L : lines) {
        s->link.rough(L.ping, L.loss);
        step(180);

        // --- a tree: standing, or falling, and never neither ---
        TreeInstance tree;
        float near_by = 60.0f;
        for (const TreeInstance& t : s->world.tree_field().standing()) {
            const float d = std::hypot(t.x - home[0], t.z - home[1]);
            if (d > 8.0f && d < near_by && t.height > 8.0f && !used.count(t.id) && S.props.species[size_t(t.species)].hardness <= 2) { near_by = d; tree = t; }
        }
        if (near_by >= 60.0f) { check(false, "there is a tree to fell"); return; }
        used.insert(tree.id);
        struct { int looks = 0, none = 0, both = 0, clumps = 0, falling = 0, gap = 0, worst_gap = 0; float least = 9.0f, most = 0.0f; } T;
        const engine::TreeShape& shape = S.props.tree(tree);
        look = [&] {
            bool stands = false, whole = false;
            for (const TreeInstance& t : f.world.tree_field().standing()) stands = stands || t.id == tree.id;
            float length = 0.0f;
            int clumps = 0;
            for (const TreeGpuInstance& g : pic.wood()) {
                if (g.id != tree.id) continue;
                const uint32_t kind = g.mode & 0xF;
                whole = whole || kind == engine::kTreeLog;
                if (kind == engine::kTreePiece && ((g.mode >> 8) & 0xFF) == 0) length += g.clip_hi - g.clip_lo;
                clumps += kind == engine::kTreeDebris ? 1 : 0;
            }
            ++T.looks;
            const bool there = stands || whole || length > 0.0f;
            T.none += there ? 0 : 1;
            T.gap = there ? 0 : T.gap + 1;
            T.worst_gap = (std::max)(T.worst_gap, T.gap);
            T.both += stands && (whole || length > 0.0f) ? 1 : 0;
            T.clumps = (std::max)(T.clumps, clumps);
            T.falling += whole ? 1 : 0;
            if (length > 0.0f) { T.least = (std::min)(T.least, length); T.most = (std::max)(T.most, length); }
        };
        thrown = seen_thrown = Shown();
        TreeFelling::WoodShape blow;
        blow.key = tree.id;
        S.felling.chop_wood(blow, float(s->t), 1.0f, nullptr, 0);
        step(90);
        const int shook = seen_thrown.shakes;
        pic.struck(tree.id, float(s->t));                    // this one is their own
        S.felling.chop_wood(blow, float(s->t), 1.0f, nullptr, 0);
        step(90);
        std::snprintf(line, sizeof line, "%s: a tree somebody strikes shakes %d time, and %d more for their own blow, which it has shaken for", L.name, shook, seen_thrown.shakes - shook);
        check(shook == 1 && seen_thrown.shakes == shook, line);
        for (int k = 0; k < 60 && !s->world.tree_field().is_felled(tree.id); ++k) {
            TreeFelling::WoodShape w;
            w.key = tree.id;
            S.felling.chop_wood(w, float(s->t), 15.0f, nullptr, 0);
        }
        step(60 * 14);
        std::snprintf(line, sizeof line, "%s: a tree is felled, and is seen standing, falling or lying in all but %d of %d frames (%d at a time), falling in %d, never twice over (%d); its crown comes off in %d clumps", L.name, T.none,
                      T.looks, T.worst_gap, T.falling, T.both, T.clumps);
        // The two words of it go one behind the other: one can be lost, and asked for again.
        check(T.none <= (L.loss > 0.0f ? 40 : 0) && T.falling > 30 && T.both == 0 && T.clumps == S.felling.tuning().debris_pieces && shape.top > 0.0f, line);
        // Cut in two where it lies: as long in all as it was, in every frame.
        T.least = 9.0e9f;
        T.most = 0.0f;
        T.none = 0;
        step(30);
        {
            const float was = T.most;
            for (int k = 0; k < 60; ++k) {
                std::vector<TreeFelling::WoodShape> wood;
                S.felling.wood_near(&s->people[0].feet[0], 80.0f, wood);
                bool cut = false;
                for (const TreeFelling::WoodShape& w : wood) {
                    TreeFelling::LogState l;
                    if (cut || !w.piece || !S.felling.log_state(w.key, l) || l.tree != tree.id || l.stage != 0) continue;
                    S.felling.chop_wood(w, float(s->t), 30.0f, nullptr, 0);
                    cut = true;
                }
                if (!cut) break;
            }
            step(60 * 3);
            std::snprintf(line, sizeof line, "... cut in two, it is %.2f to %.2f of its length in every frame (missing in %d)", double(T.least / was), double(T.most / was), T.none);
            check(was > 0.0f && T.none == 0 && T.least > 0.99f * was && T.most < 1.01f * was, line);
        }
        look = nullptr;
        // ... and the halves into firewood.
        for (int k = 0; k < 60; ++k) {
            std::vector<TreeFelling::WoodShape> wood;
            S.felling.wood_near(&s->people[0].feet[0], 80.0f, wood);
            bool cut = false;
            for (const TreeFelling::WoodShape& w : wood) {
                TreeFelling::LogState l;
                if (cut || !w.piece || !S.felling.log_state(w.key, l) || l.tree != tree.id || l.stage != 1) continue;
                S.felling.chop_wood(w, float(s->t), 30.0f, nullptr, 0);
                cut = true;
            }
            if (!cut) break;
        }
        step(60 * 2);
        {
            std::string all;
            bool right = true;
            for (const char* row : {"leaf", "wood_chip", "dust", "log_land", "grass_blade", "dirt", "grit", "splinter", "sawdust"}) {
                const int a = thrown.n[row], b = seen_thrown.n[row];
                all += std::string(all.empty() ? "" : ", ") + row + " " + std::to_string(a) + "/" + std::to_string(b);
                // What comes of contacts there comes of what is seen here: about as much, not to the burst.
                const std::string r = row;
                right = right && (r == "splinter" || r == "sawdust" ? a > 0 && a == b : r == "leaf" || r == "dust" || r == "log_land" ? a > 0 && b > 0 && b <= 3 * a + 3 && 3 * b + 3 >= a : b <= 3 * a + 6);
            }
            std::snprintf(line, sizeof line, "%s: what it throws up as it falls and is cut, where it happens/as it is seen: %s", L.name, all.c_str());
            check(right, line);
        }

        // --- blows, staggers, flinches ---
        const uint32_t satyr = put("satyr", 3.0f, 2.0f, 5000.0f);
        const uint64_t serial = S.creatures.find_live(satyr)->serial;
        S.combat.take_flinched();
        struct { std::vector<double> landed, seen; int staggers = 0, flinches = 0, saw_staggers = 0, saw_flinches = 0; double off = 0.0; } B;
        look = [&] {
            const Picture::Body* b = pic.body(serial);
            Tracks::Seen q;
            if (!b || !f.mirror.tracks.drawn(Place::Of::Creature, serial, q)) return;
            if (b->began) B.seen.push_back(q.at + double(b->lands));
            B.saw_staggers += b->staggered ? 1 : 0;
            B.saw_flinches += b->flinched ? 1 : 0;
        };
        std::vector<double>& landed = B.landed;
        for (int i = 0; i < 60 * 14; ++i) {
            step(1);
            float left = 0.0f;
            int at = 0;
            if (S.combat.blow(satyr, left, at) && left > 0.0f) {
                const double when = s->feed.stamp(What::Creature) + double(left);
                if (landed.empty() || std::fabs(landed.back() - when) > 0.1) landed.push_back(when);
            }
        }
        // One lost to a stagger too soon to be told of is no blow anybody saw.
        size_t matched = 0;
        for (double w : B.seen) { double best = 9.0; for (double h : landed) best = (std::min)(best, std::fabs(h - w)); matched += best < 0.03 ? 1 : 0; B.off = (std::max)(B.off, best); }
        std::snprintf(line, sizeof line, "... a satyr strikes %zu times, and is seen to begin %zu blows, each once and to land when it did (%.3f s)", landed.size(), B.seen.size(), B.off);
        check(landed.size() >= 3 && matched == B.seen.size() && B.seen.size() + 1 >= landed.size() && B.seen.size() <= landed.size(), line);
        // Knocked off its feet.
        auto strike = [&](uint32_t id, float poise) {
            Simulation::Strike q;
            q.id = id;
            q.damage = 10.0f;
            q.poise = poise;
            q.dir[0] = 1.0f;
            const uint64_t was = S.tally.staggers;
            S.strike(q);
            if (S.tally.staggers > was) ++B.staggers; else ++B.flinches;
        };
        for (int i = 0; i < 3; ++i) { strike(satyr, 1.0e4f); step(180); }
        // One that never strikes: a blow it was making would hide a flinch.
        look = nullptr;
        S.creatures.remove(satyr);
        const uint32_t ewe = put("amalthea", 4.0f, 3.0f, 5000.0f);
        const uint64_t hers = S.creatures.find_live(ewe)->serial;
        step(90);
        // What it is and where it is are of one moment: struck there, it flinches there,
        // and not as the word of it comes, which is sooner than that is drawn.
        double struck = 0.0, early = 9.0, late = -9.0;
        look = [&] {
            const Picture::Body* b = pic.body(hers);
            B.saw_staggers += b && b->staggered ? 1 : 0;
            B.saw_flinches += b && b->flinched ? 1 : 0;
            Tracks::Seen q;
            if (b && b->flinched && f.mirror.tracks.drawn(Place::Of::Creature, hers, q)) {
                early = (std::min)(early, q.at - struck);
                late = (std::max)(late, q.at - struck);
            }
        };
        const int before_it = B.saw_flinches;
        for (int i = 0; i < 5; ++i) { strike(ewe, 1.0f); struck = s->feed.stamp(What::Creature); step(90); }
        step(60);
        std::snprintf(line, sizeof line, "... struck hard it is seen to stagger %d times of %d, and a sheep struck to flinch %d of %d", B.saw_staggers, B.staggers, B.saw_flinches - before_it, B.flinches);
        check(B.staggers == 3 && B.saw_staggers == B.staggers && B.flinches == 5 && B.saw_flinches - before_it == B.flinches, line);
        // To a step or two. Later by what the feed holds a creature's health back for
        // (kHurtEvery), and where the word of it was lost on the way.
        std::snprintf(line, sizeof line, "... where it was when it was struck: %.3f to %.3f s from then", early, late);
        check(early > -2.5 * kStep && late < (L.loss > 0.0f ? 1.5 : double(kHurtEvery) + 3.0 * kStep), line);

        // --- put somewhere: no way there is drawn, and the renderer is told so ---
        {
            const uint32_t cuts = pic.body(hers)->cuts;
            Mob* m = S.creatures.find_live(ewe);
            const float from = m->pos[0];
            m->pos[0] = home[0] + (m->pos[0] > home[0] ? -10.0f : 10.0f);
            m->pos[2] = home[1];
            m->pos[1] = s->world.ground_below(m->pos[0], m->pos[2], s->world.ground().height(m->pos[0], m->pos[2]) + 2.0f);
            S.loco.clear();
            step(180);
            const Picture::Body* b = pic.body(hers);
            const Mob* now = S.creatures.find_live(ewe);
            const float out = b ? far(pic.mobs()[size_t(b - pic.bodies().data())].pos, now->pos) : 99.0f;
            std::snprintf(line, sizeof line, "... put fifteen metres off, it is there (%.2f m out), and known to have been put there (%u times)", double(out), b ? b->cuts - cuts : 0u);
            check(b && b->cuts == cuts + 1 && out < 2.5f && std::fabs(now->pos[0] - from) > 5.0f, line);   // it runs
        }

        // --- a death: one body, where it was, and its loot comes out as that bursts ---
        look = nullptr;
        const uint32_t sheep = put("amalthea", -5.0f, 3.0f, 20.0f);
        const uint64_t its = S.creatures.find_live(sheep)->serial;
        step(90);
        {
            pic.take_deaths();
            const Mob dead = *S.creatures.find_live(sheep);
            std::set<uint32_t> before;
            for (const Drops::Drop& d : s->world.drops().drops()) before.insert(d.id);
            size_t bodies = 0;
            float off = 9.0f;
            double burst = -1.0, loot = -1.0, warned = -1.0;
            int none = 0;
            bool gone = false;
            Simulation::Strike q;
            q.id = sheep;
            q.damage = 1.0e6f;
            S.strike(q);
            for (int i = 0; i < 60 * 8; ++i) {
                step(1);
                for (const Picture::Death& d : pic.take_deaths()) { ++bodies; off = far(d.dead.pos, dead.pos); gone = gone || d.dead.serial == its; }
                none += !pic.body(its) && bodies == 0 ? 1 : 0;
                double at = 0.0;
                const double now = f.mirror.tracks.shown_now();
                if (warned < 0.0 && f.mirror.bursts(its, at)) warned = at - now;
                if (burst < 0.0 && f.mirror.bursts(its, at) && now >= at) burst = s->t;
                if (loot < 0.0) for (const Drops::Drop& d : pic.drops.drops()) if (!before.count(d.id)) loot = s->t;
            }
            std::snprintf(line, sizeof line, "... a sheep dies: %zu body, %.2f m from where, in no frame neither alive nor dead (%d); told %.1f s before that it bursts, and its loot is seen %.2f s from then", bodies, double(off), none, warned, loot - burst);
            // Together, unless the word of the loot was lost, which costs 0.28 s each time it is:
            // at 20% 27 of 4,327 were over half a second and the last 2.3, and none never came.
            const double together = L.loss <= 0.0f ? 0.12 : L.loss < 0.1f ? 1.0 : 3.0;
            // It dies running: by no more than it goes between one word of it and the next.
            check(bodies == 1 && gone && off < 8.0f * (kPace[0] + 0.02f) * (L.loss < 0.1f ? 1.0f : 3.0f) && none == 0 && warned > 1.5 && burst > 0.0 && loot > 0.0 && std::fabs(loot - burst) < together, line);
        }

        // --- picked up: seen to go all the way ---
        {
            Drops& D = s->world.drops();
            const float at[3] = {home[0] + 2.0f, s->people[0].feet[1], home[1] + 1.0f};
            const uint32_t id = D.add("stone", 3, at, s->clock.seconds());
            step(90);
            Request q = s->asking(s->people[0], Ask::PickUp);
            q.target = id;
            for (int k = 0; k < 3; ++k) q.point[k] = s->people[0].feet[k] + (k == 1 ? 1.0f : 0.0f);
            float last[3] = {0, 0, 0};
            int seen_in = 0;
            look = [&] { for (const Drops::Drop& d : pic.drops.drops()) if (d.id == id) { for (int k = 0; k < 3; ++k) last[k] = d.pos[k]; seen_in += d.pulled ? 1 : 0; } };
            s->link.ask(1, q, nullptr);
            step(150);
            look = nullptr;
            bool there = false;
            for (const Drops::Drop& d : pic.drops.drops()) there = there || d.id == id;
            std::snprintf(line, sizeof line, "... a stone picked up is seen on its way for %.2f s, last %.2f m from their middle, and no more after", double(seen_in) * kStep, double(far(last, q.point)));
            check(!there && seen_in > 8 && far(last, q.point) < 0.6f, line);
        }
        for (const Mob& m : std::vector<Mob>(S.creatures.live())) S.creatures.remove(m.id);
        step(90);

        // --- their own dig: at once, and then the host's ---
        {
            const int pick = s->items.find("horn_pick");
            const float r = s->items[pick].tool.dig_radius_m;
            Person& p = *s->person(2);
            auto same = [&] {
                size_t n = 0;
                std::vector<uint64_t> a, b;
                things(s->stores(), What::Brick, a);
                things(f.stores, What::Brick, b);
                std::sort(a.begin(), a.end());
                std::sort(b.begin(), b.end());
                if (a != b) return size_t(999);
                for (uint64_t k : a) n += mark(s->stores(), What::Brick, k) == mark(f.stores, What::Brick, k) ? 0 : 1;
                return n;
            };
            static float across = 0.0f;
            across += 1.5f;
            const float x = p.feet[0] + 0.5f, z = p.feet[2] - 3.0f + across;
            const float top = std::floor(s->world.ground_below(x, z, p.feet[1] + 4.0f) * 2.0f) * 0.5f;
            int waited = 0, late = 0;
            std::string why;
            float shallow = 9.0f;
            auto dig = [&](float dx, float y, float radius) {
                Request q = s->asking(p, Ask::Dig);
                q.item = pick;
                q.radius = radius;
                q.point[0] = std::floor((x + dx) * 2.0f) * 0.5f;
                q.point[1] = y;
                q.point[2] = std::floor(z * 2.0f) * 0.5f;
                for (int k = 0; k < 3; ++k) q.hit[k] = q.point[k];
                q.dir[0] = 0.0f; q.dir[1] = -1.0f; q.dir[2] = 0.0f;
                const uint32_t g = f.mirror.guess_dig(q.point, radius, false, 1);
                late += f.world.edited_density(q.point[0], q.point[1], q.point[2]) > 0.0f ? 1 : 0;   // open at once
                ++waited;
                s->link.ask(2, q, [&, g](const Answer& a) { f.mirror.answered(g, a.ok); why += std::string(a.ok ? "ok" : why_text(a.why)) + ", "; });
            };
            const uint64_t right = f.mirror.tally.guessed_right, bricks = f.mirror.tally.amiss;
            for (int i = 0; i < 6; ++i) {
                dig(0.5f * float(i / 2), top - 0.5f * float(i % 2), r);        // within reach of where they stand
                // Somebody else digs into the same ground meanwhile.
                s->world.dig(x + 1.0f, top - 0.5f * float(i), z + 1.0f, 0.5f, -4.0f, 1);
                step(7);
            }
            const float deep[3] = {std::floor(x * 2.0f) * 0.5f, top - 9.0f, std::floor(z * 2.0f) * 0.5f};
            const float rock = f.world.edited_density(deep[0], deep[1], deep[2]);
            dig(0.0f, deep[1], r);                          // further down than that pick goes: refused
            const float guessed = f.world.edited_density(deep[0], deep[1], deep[2]);
            step(120);
            shallow = f.world.edited_density(deep[0], deep[1], deep[2]);
            const size_t differ = same();
            std::snprintf(line, sizeof line, "... %d digs of their own are all open at once (%d not), %llu were the host's too, and with somebody else digging there the ground ends the host's (%zu bricks differ, %zu guesses left, %llu asked for again) %s", waited, late,
                          static_cast<unsigned long long>(f.mirror.tally.guessed_right - right), differ, f.mirror.guesses(), static_cast<unsigned long long>(f.mirror.tally.amiss - bricks), why.c_str());
            check(late == 0 && differ == 0 && f.mirror.guesses() == 0 && f.mirror.tally.guessed_right - right == 6 && f.mirror.tally.amiss == bricks, line);
            std::snprintf(line, sizeof line, "... and one that is refused is rock again (%.2f, guessed %.2f, now %.2f)", double(rock), double(guessed), double(shallow));
            // Through memory it is refused before anybody could look.
            check(rock > 0.0f && (guessed <= 0.0f || L.ping <= 0.0f) && shallow == rock, line);
        }
    }
    // --- a person put a little way off by the host: there, not slid there ---
    {
        s->link.rough(0.0f, 0.0f);
        step(120);
        Person& p = s->people[0];
        Tracks::Seen q;
        const float x = p.feet[0];
        auto move = [&](bool said) {
            float between = 0.0f;
            const float a = p.feet[0], b = a + 3.0f;
            p.feet[0] = b;
            if (said) s->feed.let_jump(1);
            for (int i = 0; i < 90; ++i) {
                step(1);
                if (f.mirror.tracks.drawn(Place::Of::Person, 1, q)) between = (std::max)(between, (std::min)(std::fabs(q.p.pos[0] - a), std::fabs(q.p.pos[0] - b)));
            }
            return between;
        };
        const float slid = move(false), put_there = move(true);
        // What waves and clouds go by. Behind by the road's half and what it wobbles, or one lost.
        std::snprintf(line, sizeof line, "their clock never goes back (%d), and is never more than %.2f s from the host's", clock_back, clock_off);
        check(clock_back == 0 && clock_off < 0.5, line);
        std::snprintf(line, sizeof line, "somebody the host puts three metres off is there with nothing between, once it says so (%.2f m from both at most; %.2f if it does not)", double(put_there), double(slid));
        check(put_there < 0.05f && slid > 0.5f && p.feet[0] > x + 5.9f, line);
    }
}

void bandwidth_test(const std::function<void(bool, const char*)>& check) {
    using namespace engine::server;
    char line[400];
    std::string err;
    std::unique_ptr<Server> s(new Server);
    if (!s->open(0, err)) { check(false, err.c_str()); return; }
    s->clock.set(12.0 * 3600.0);
    s->world.set_game_time(s->clock.seconds());
    s->settle();
    Person p = s->people[0];
    p.id = 2;
    s->people.push_back(p);
    std::map<int, std::unique_ptr<Friend> > friends;
    const auto arrives = s->link.on_event;
    s->link.on_event = [&](int id, const Event& e) { if (e.tell == Tell::Arrived || !friends.count(id)) arrives(id, e); else friends[id]->mirror.hear(e); };
    auto join = [&](int id) {
        friends[id].reset(new Friend);
        const bool ok = friends[id]->open(*s, id, err);
        s->feed.join(id);
        return ok;
    };
    s->link.rough(0.15f, 0.02f);
    if (!join(2)) { check(false, err.c_str()); return; }
    for (int i = 0; i < 120; ++i) s->step(kStep);
    const float x0 = s->people[0].feet[0], z0 = s->people[0].feet[2];
    auto ground = [&](float x, float z) { return s->world.ground_below(x, z, s->world.ground().height(x, z) + 6.0f); };
    // One digs, a swing in 0.6 s; one builds, a piece in two; a tree is chopped at and
    // falls; what lies about is picked up; the creatures of the place are awake.
    const int wall = s->pieces.find("wood_wall_2x2"), pick = s->items.find("horn_pick");
    const uint64_t before = s->link.tally.down;
    std::vector<uint64_t> each;
    uint64_t last = before;
    const TreeInstance* t = nullptr;
    float best = 1.0e9f;
    for (const TreeInstance& k : s->world.tree_field().standing())
        if (std::hypot(k.x - x0, k.z - z0) < best) { best = std::hypot(k.x - x0, k.z - z0); t = &k; }
    const TreeInstance tree = *t;
    const int seconds = 60;
    for (int i = 0; i < 60 * seconds; ++i) {
        if (i % 36 == 0) {
            Request q = s->asking(s->people[0], Ask::Dig);
            const float x = std::round((x0 + 0.5f * float(i / 36 % 6)) * 2.0f) * 0.5f, z = std::round((z0 - 1.5f - 0.5f * float(i / 216 % 3)) * 2.0f) * 0.5f;
            q.point[0] = q.hit[0] = x;
            q.point[1] = q.hit[1] = std::floor(ground(x, z) * 2.0f) * 0.5f;
            q.point[2] = q.hit[2] = z;
            q.radius = 0.5f;
            q.item = pick;
            s->link.ask(1, q, nullptr);
        }
        if (i % 120 == 60) {
            const float at[3] = {x0 + 2.0f * float(i / 120 % 10), 0.0f, z0 + 8.0f + 2.0f * float(i / 1200)}, turn[4] = {0, 0, 0, 1};
            const float on[3] = {at[0], ground(at[0], at[2]), at[2]};
            s->builds.place(wall, on, turn, s->clock.seconds(), true);
        }
        if (i % 60 == 30) { engine::TreeFelling::WoodShape w; w.key = tree.id; s->sim.felling.chop_wood(w, float(s->t), 15.0f, nullptr, 0); }
        if (i % 180 == 90) { const float at[3] = {x0 + 1.0f, s->people[0].feet[1] + 1.0f, z0}; s->world.drops().add("wood", 2, at, s->clock.seconds()); }
        if (i % 180 == 170)
            for (const engine::Drops::Drop& d : s->world.drops().drops()) {
                if (!engine::Drops::reachable(d) || std::hypot(d.pos[0] - x0, d.pos[2] - z0) > 5.0f) continue;
                Request q = s->asking(s->people[0], Ask::PickUp);
                q.target = d.id;
                for (int k = 0; k < 3; ++k) q.point[k] = s->people[0].feet[k];
                s->link.ask(1, q, nullptr);
                break;
            }
        s->step(kStep);
        friends[2]->mirror.update(float(kStep));
        if (i % 60 == 59) { each.push_back(s->link.tally.down - last); last = s->link.tally.down; }
    }
    // Answers and arrivals of the first player's are on the same line here: they count too.
    const double mean = double(s->link.tally.down - before) / double(seconds);
    const uint64_t worst = *std::max_element(each.begin(), each.end());
    std::snprintf(line, sizeof line, "a minute of two people at work: %.2f KB/s down to one of them, %.2f in the worst second (the target is 32)",
                  mean / 1024.0, double(worst) / 1024.0);
    check(mean > 0.0 && mean < 8.0 * 1024.0 && worst < 32 * 1024, line);
    // Then everything there is, to somebody new.
    const uint64_t had = s->link.tally.down;
    s->people.push_back(p);
    s->people.back().id = 3;
    s->feed.leave(2);
    friends.erase(2);
    if (!join(3)) { check(false, err.c_str()); return; }
    int n = 0;
    for (; n < 60 * 60 && !friends[3]->mirror.whole(); ++n) s->step(kStep);
    size_t amiss = 0;
    const std::string how = apart(*s, *friends[3], s->people[0], amiss);
    std::snprintf(line, sizeof line, "joining it: %.1f KB in %.1f s%s", double(s->link.tally.down - had) / 1024.0, double(n) * kStep, how.c_str());
    check(friends[3]->mirror.whole() && amiss == 0, line);
    friends.erase(3);

    // A FIGHT, the busiest there is with four: they stand together, running about, five
    // satyrs at them and a herd running from it all, and a tree comes down.
    s.reset(new Server);
    if (!s->open(0, err)) { check(false, err.c_str()); return; }
    s->clock.set(12.0 * 3600.0);
    s->world.set_game_time(s->clock.seconds());
    s->sim.table.spawns.clear();
    s->settle();
    const auto mine = s->link.on_event;
    s->link.on_event = [&](int id, const Event& e) { if (e.tell == Tell::Arrived || !friends.count(id)) mine(id, e); else friends[id]->mirror.hear(e); };
    const auto up = s->link.on_places;
    s->link.on_places = [&](int id, bool from_them, const Places& q) { if (from_them) up(id, true, q); else if (friends.count(id)) friends[id]->mirror.hear(q); };
    s->link.rough(0.15f, 0.02f);
    const float cx = s->people[0].feet[0], cz = s->people[0].feet[2];
    std::vector<Person> own(4);
    for (int k = 0; k < 4; ++k) {
        own[size_t(k)].id = k + 1;
        own[size_t(k)].look.name = "Somebody" + std::to_string(k);
        own[size_t(k)].look.there = true;
        own[size_t(k)].look.hand = s->items.find("stone_axe");
        s->stand(own[size_t(k)], cx + 2.0f * float(k), cz);
        if (k == 0) continue;
        own[size_t(k)].elsewhere = true;
        s->people.push_back(own[size_t(k)]);
        if (!join(k + 1)) { check(false, err.c_str()); return; }
    }
    auto put = [&](const char* kind, float dx, float dz) {
        const float at[3] = {cx + dx, s->world.ground_below(cx + dx, cz + dz, s->world.ground().height(cx + dx, cz + dz) + 2.0f), cz + dz};
        s->sim.creatures.find_live(s->sim.creatures.spawn_at(s->sim.table.find(kind), at, 0.0f, s->clock.seconds()))->health = 1.0e4f;
    };
    for (int k = 0; k < 5; ++k) put("satyr", 14.0f * std::sin(float(k)), 14.0f * std::cos(float(k)));
    for (int k = 0; k < 5; ++k) put("amalthea", 20.0f + 2.0f * float(k), 10.0f);
    TreeInstance falls;
    best = 1.0e9f;
    for (const TreeInstance& k : s->world.tree_field().standing()) {
        const float d = std::hypot(k.x - cx, k.z - cz);
        if (d > 5.0f && d < best && k.height > 8.0f) { best = d; falls = k; }
    }
    uint64_t from = 0, from_places = 0, up0 = 0;
    each.clear();
    std::vector<double> ms;
    for (int i = 0; i < 60 * 25; ++i) {
        for (Person& q : own) {
            const float a = float(i) * float(kStep) * 0.8f + 1.6f * float(q.id), r = 4.0f + float(q.id);
            q.speed = 0.8f * r;
            q.yaw = a + 1.57f;
            q.feet[0] = cx + r * std::sin(a);
            q.feet[2] = cz + r * std::cos(a);
            q.feet[1] = ground(q.feet[0], q.feet[2]);
            // Never still: one swing after another, and who bleeds changes with every blow.
            q.act = Act::Swing;
            q.with = q.look.hand;
            q.act_t = std::fmod(float(i) * float(kStep), 0.8f);
            q.look.bleeding = (i / 90 + q.id) % 3 == 0;
            if (q.id == 1) s->people[0] = q; else { friends[q.id]->mirror.me(Server::body(q)); friends[q.id]->mirror.voice.look(q.look); }
        }
        if (i == 60 * 8)
            for (int k = 0; k < 40 && !s->world.tree_field().is_felled(falls.id); ++k) {
                engine::TreeFelling::WoodShape w;
                w.key = falls.id;
                s->sim.felling.chop_wood(w, float(s->t), 15.0f, nullptr, 0);
            }
        if (i % 20 == 0) {
            // Everybody hits something.
            const std::vector<engine::mobs::Mob>& live = s->sim.creatures.live();
            Simulation::Strike b;
            b.id = live[size_t(i / 20) % 5].id;
            b.damage = 5.0f;
            b.poise = 4.0f;
            s->sim.strike(b);
        }
        s->step(kStep);
        if (i % 30 == 7) {                                    // one more than it would, to time it
            const Clock::time_point a = Clock::now();
            s->feed.update(0.0f, s->clock.rate(), true);
            ms.push_back(ms_since(a));
        }
        for (int k = 2; k <= 4; ++k) friends[k]->mirror.update(float(kStep));
        // Not the joining.
        if (i == 60 * 5) { from = last = s->link.tally.down; from_places = s->link.tally.places; up0 = s->link.tally.bytes; }
        if (i > 60 * 5 && i % 60 == 0) { each.push_back(s->link.tally.down - last); last = s->link.tally.down; }
    }
    std::sort(ms.begin(), ms.end());
    const double over = double(each.size()) * 3.0 * 1024.0;
    const double fight = double(last - from) / over, of_places = double(s->link.tally.places - from_places) / over;
    const double most = double(*std::max_element(each.begin(), each.end())) / 3.0 / 1024.0;
    std::snprintf(line, sizeof line, "a fight, four players, five satyrs, a herd and a tree coming down: %.1f KB/s down to each, %.1f of it places, %.1f in the worst second, against 32; telling them takes the host %.3f ms", fight,
                  of_places, most, ms[ms.size() / 2]);
    check(s->world.tree_field().is_felled(falls.id) && fight > 2.0 && most < 32.0 && up0 > 0, line);
}

// SOMEBODY ELSE'S BODY: each thing a person can be at, one after another, on the host's own
// player and on one at another machine, as the host sees the second and as a third sees both.
// They go along a line at one pace, so where one is drawn says which moment of theirs is
// drawn, and everything else of them has to be of that moment.
void people_test(const std::function<void(bool, const char*)>& check) {
    using namespace engine::server;
    char line[600];
    std::string err;
    std::unique_ptr<Server> s(new Server);
    if (!s->open(0, err)) { check(false, err.c_str()); return; }
    s->clock.set(12.0 * 3600.0);
    s->world.set_game_time(s->clock.seconds());
    s->world.set_rain(0.0f);
    s->sim.table.spawns.clear();
    s->settle();
    const float home[2] = {s->people[0].feet[0], s->people[0].feet[2]};
    for (int id = 2; id <= 3; ++id) {
        Person p;
        p.id = id;
        p.elsewhere = true;
        s->stand(p, home[0], home[1] + 3.0f * float(id));
        s->people.push_back(p);
    }
    std::map<int, std::unique_ptr<Friend> > friends;
    const auto arrives = s->link.on_event;
    s->link.on_event = [&](int id, const Event& e) { if (e.tell == Tell::Arrived || !friends.count(id)) arrives(id, e); else friends[id]->mirror.hear(e); };
    const auto up = s->link.on_places;
    s->link.on_places = [&](int id, bool from_them, const Places& p) { if (from_them) up(id, from_them, p); else if (friends.count(id)) friends[id]->mirror.hear(p); };
    for (int id = 2; id <= 3; ++id) {
        friends[id].reset(new Friend);
        if (!friends[id]->open(*s, id, err)) { check(false, err.c_str()); return; }
        s->feed.join(id);
    }
    Picture pic;
    pic.init(friends[3]->stores, friends[3]->mirror);
    People host;
    const engine::player::ItemTable& items = s->items;
    const int axe = items.find("stone_axe"), spear = items.find("spear"), bow = items.find("bow"), torch = items.find("torch"),
              shield = items.find("shield"), hood = items.find("wool_hood");
    int shield_item = shield;
    for (int i = 0; i < items.size() && shield_item < 0; ++i)
        if (items[i].kind == engine::player::ItemKind::Wear && items[i].wear.slot == engine::player::kWearShield) shield_item = i;
    check(axe >= 0 && spear >= 0 && bow >= 0 && torch >= 0 && shield_item >= 0 && hood >= 0, "there is an axe, a spear, a bow, a torch, a shield and a hood");

    // The rules one at a time.
    {
        // A field of a look that is not the same is seen to be, each of them.
        typedef std::function<void(PersonState&)> Change;
        const std::vector<Change> fields = {[](PersonState& p) { p.name = "Nobody"; }, [](PersonState& p) { p.there = false; }, [&](PersonState& p) { p.wears[2] = hood; },
                                            [&](PersonState& p) { p.hand = axe; }, [](PersonState& p) { p.lit = true; }, [](PersonState& p) { p.on_arm = true; },
                                            [](PersonState& p) { p.bleeding = true; }, [](PersonState& p) { p.burning = true; }};
        PersonState was;
        was.name = "Theseus";
        was.there = true;
        Looks a, b;
        a.set(2, was, 0.0);
        Stores one = s->stores(), other = s->stores();
        one.looks = &a;
        other.looks = &b;
        size_t seen = 0, told = 0;
        const float at[2] = {home[0], home[1]};
        std::vector<std::string> how;
        b.set(2, was, 0.0);
        const size_t same = differences(one, other, at, 100.0f, 4, how);
        for (const Change& c : fields) {
            PersonState q = was;
            c(q);
            b.set(2, q, 1.0);
            seen += differences(one, other, at, 100.0f, 4, how) == 1 ? 1 : 0;
            told += b.all[2].when == 1.0 ? 1 : 0;
            b.all.clear();
            b.set(2, was, 0.0);
        }
        std::snprintf(line, sizeof line, "each of the %zu things a person is known by counts as a change of them (%zu) and as a difference (%zu), and none is none (%zu)", fields.size(), told, seen, same);
        check(same == 0 && seen == fields.size() && told == fields.size(), line);

        std::string longest(size_t(kMaxName) - 1, 'a');
        longest += "\xC3\xA9";                              // an e with its accent, half of which has room
        check(sendable("a\nb") == "ab" && sendable("\xC3\xA9") == "\xC3\xA9" && sendable(longest).size() == size_t(kMaxName) - 1, "a name has no line in it, and is cut at a whole letter");

        People one_of;
        Place p;
        p.of = Place::Of::Person;
        p.act = Act::Swing;
        p.act_t = 0.1f;
        p.with = axe;
        auto look = [&](double when, bool there) {
            PersonState q = was;
            q.there = there;
            one_of.begin();
            one_of.see(2, p, when, false, q, items, 1.0f / 60.0f);
            one_of.end();
            return one_of.all().empty() ? engine::server::Person() : one_of.all()[0];
        };
        const engine::server::Person first = look(1.0, true);
        p.stagger = 0.3f;
        const engine::server::Person struck = look(1.02, true);
        p.stagger = 0.0f;
        const bool away = look(1.04, false).id != 2;
        const engine::server::Person again = look(1.06, true);
        check(first.act == Act::Swing && first.began && struck.act == Act::None && struck.staggered, "a stagger ends what they were at");
        check(away && again.id == 2 && again.cuts != first.cuts, "one who was gone for a picture is another body when they are back");
    }

    // What they do, by the second.
    const auto script = [&](float t, Person& p) {
        p.act = Act::None;
        p.act_t = p.stagger = 0.0f;
        p.with = -1;
        p.crouched = p.swimming = false;
        PersonState& L = p.look;
        L.name = p.id == 1 ? "Theseus" : "Ariadne";
        L.there = true;
        L.hand = axe;
        L.lit = L.on_arm = L.bleeding = L.burning = false;
        for (int& w : L.wears) w = -1;
        auto at = [&](Act a, float since, float length, int with) {
            if (t < since || t >= since + length) return;
            p.act = a;
            p.act_t = t - since;
            p.with = with;
        };
        const float swing = act_length(items, Act::Swing, axe), dodge = act_length(items, Act::Dodge, 1);
        at(Act::Swing, 0.50f, swing, axe);
        at(Act::Swing, 0.52f + swing, swing, axe);         // and the next at once
        at(Act::Dodge, 2.63f, dodge, 1);
        L.wears[engine::player::kWearShield] = shield_item;
        L.on_arm = t < 5.0f;
        if (t >= 3.6f && t < 4.6f) { p.act = Act::Guard; p.act_t = t < 4.11f ? kActMost : t - 4.11f; }
        if (t >= 5.0f) L.hand = bow;
        if (t >= 5.2f && t < 5.9f) { p.act = Act::Draw; p.act_t = (std::min)(1.0f, (t - 5.2f) / 0.6f); p.with = bow; }
        at(Act::Loosed, 5.9f, act_length(items, Act::Loosed, bow), bow);
        if (t >= 6.5f) L.hand = spear;
        if (t >= 6.7f && t < 7.3f) { p.act = Act::Aim; p.act_t = (t - 6.7f) / 0.6f; p.with = spear; }
        if (t >= 7.3f && t < 7.6f) { p.act = Act::Throw; p.act_t = -(7.6f - t) / 0.3f; p.with = spear; }
        at(Act::Thrown, 7.6f, act_length(items, Act::Thrown, spear), spear);
        if (t >= 7.6f) L.hand = -1;
        if (t >= 8.5f && t < 9.0f) p.stagger = 9.0f - t;
        at(Act::Flinch, 9.4f, 0.5f, -1);
        at(Act::Swing, 10.2f, act_length(items, Act::Swing, -1), -1);      // the fist
        p.crouched = t >= 11.0f && t < 11.8f;
        p.swimming = t >= 12.0f && t < 12.8f;
        if (t >= 11.5f) { L.hand = torch; L.lit = true; L.wears[engine::player::kWearHead] = hood; }
        L.bleeding = t >= 9.0f && t < 10.5f;
        L.burning = t >= 12.0f;
        p.pitch = 0.5f * std::sin(t);
    };
    const float kPaceOf = 3.0f, kLength = 13.5f;
    struct Then { float x; Person p; };
    struct Seer {                                            // one looking at one
        const char* who;
        int of;
        size_t looks = 0, missing = 0, wrong_act = 0, wrong_look = 0, wrong_way = 0;
        float act_off = 0.0f, level_off = 0.0f, stagger_off = 0.0f;
        std::vector<std::pair<int, int> > begun;
        int staggers = 0, cuts = 0, cuts0 = -1;
    };
    const struct { const char* name; float ping, loss, slack; } lines[] = {
        {"through memory", 0.0f, 0.0f, 0.055f}, {"at 150 ms and 2% loss", 0.15f, 0.02f, 0.30f}, {"at 150 ms and 30% loss", 0.15f, 0.30f, 1.5f}};
    for (const auto& L : lines) {
        s->link.rough(L.ping, L.loss);
        std::map<int, Person> own;
        for (const Person& p : s->people) own[p.id] = p;
        std::map<int, std::vector<Then> > been;
        std::vector<Seer> seers = {{"the host of one elsewhere", 2}, {"one elsewhere of the host's own", 1}, {"one elsewhere of another", 2}};
        bool watch = false;
        float t = -4.0f;                                     // standing about first, until the clocks agree
        for (auto& o : own) { o.second.feet[0] = home[0]; o.second.feet[2] = home[1] + 3.0f * float(o.first); }
        for (const auto& o : own) s->feed.let_jump(o.first);
        for (int i = 0; t < kLength + 2.0f; ++i, t += float(kStep)) {
            for (auto& o : own) {
                Person& p = o.second;
                script(t, p);
                if (t > -0.5f) { p.speed = kPaceOf; p.yaw = 1.5707963f; p.feet[0] += kPaceOf * float(kStep); }
                been[o.first].push_back({p.feet[0], p});
                if (o.first == 1) s->people[0] = p;
                else { friends[o.first]->mirror.me(Server::body(p)); friends[o.first]->mirror.voice.look(p.look); }
            }
            s->step(kStep);
            for (auto& f : friends) f.second->mirror.update(float(kStep));
            pic.update(float(kStep), float(s->t));
            host.begin();
            Tracks::Seen at;
            PersonState is;
            if (s->feed.bodies.drawn(2, at, is)) host.see(2, at.p, at.at, at.cut, is, items, float(kStep));
            host.end();
            watch = t > 0.2f && t < kLength;
            for (size_t k = 0; k < seers.size(); ++k) {
                Seer& q = seers[k];
                const engine::server::Person* p = nullptr;
                for (const engine::server::Person& c : (k == 0 ? host : pic.people).all()) if (c.id == q.of) p = &c;
                if (!watch) continue;
                if (!p) { ++q.missing; continue; }
                ++q.looks;
                if (p->began) q.begun.push_back(std::make_pair(int(p->act), p->with));
                q.staggers += p->staggered ? 1 : 0;
                if (q.cuts0 < 0) q.cuts0 = int(p->cuts);
                q.cuts = int(p->cuts) - q.cuts0;
                // Which moment of theirs this is.
                const std::vector<Then>& b = been[q.of];
                size_t n = 0;
                while (n + 1 < b.size() && b[n + 1].x <= p->at[0]) ++n;
                const Person& truth = b[n].p;
                const float ahead = (p->at[0] - b[n].x) / kPaceOf;
                // Within a step or so of a change either is right.
                auto any = [&](const std::function<bool(const Person&)>& ok, float within) {
                    const size_t w = size_t(within / float(kStep)) + 1;
                    for (size_t j = n > w ? n - w : 0; j < b.size() && j <= n + w; ++j) if (ok(b[j].p)) return true;
                    return false;
                };
                const bool same = p->stagger >= 0.0f || any([&](const Person& w) { return w.act == p->act && w.with == p->with; }, 0.02f);
                // What a lost word would have told of is made good by the next.
                if (!same && !any([&](const Person& w) { return w.act == p->act && w.with == p->with; }, 0.055f + 6.0f * L.loss)) ++q.wrong_act;
                if (p->act == truth.act && p->with == truth.with && p->act != Act::None && !(p->act == Act::Guard && truth.act_t > 1.0f)) {
                    if (runs(p->act)) q.act_off = (std::max)(q.act_off, std::fabs(p->act_t - truth.act_t - ahead));
                    else q.level_off = (std::max)(q.level_off, std::fabs(p->act_t - truth.act_t));
                }
                q.wrong_look += any([&](const Person& w) { return w.look == p->is; }, 0.055f + (L.loss > 0.0f ? L.slack : 0.0f)) ? 0 : 1;
                q.wrong_way += any([&](const Person& w) { return w.crouched == p->crouched && w.swimming == p->swimming && std::fabs(w.pitch - p->pitch) < 0.02f; }, 0.055f + 6.0f * L.loss) ? 0 : 1;
            }
        }
        const std::vector<std::pair<int, int> > right = {{int(Act::Swing), axe}, {int(Act::Swing), axe}, {int(Act::Dodge), 1}, {int(Act::Loosed), bow},
                                                         {int(Act::Thrown), spear}, {int(Act::Flinch), -1}, {int(Act::Swing), -1}};
        for (const Seer& q : seers) {
            std::string begun;
            for (const auto& b : q.begun) begun += std::to_string(b.first) + " ";
            std::snprintf(line, sizeof line, "%s, %s: in %zu pictures (missing from %zu) they are at what they were at that moment in all but %zu, its clock out by %.3f s and how far drawn by %.2f; moving as they were in all but %zu", L.name, q.who,
                          q.looks, q.missing, q.wrong_act, double(q.act_off), double(q.level_off), q.wrong_way);
            check(q.looks > 700 && q.missing == 0 && q.wrong_act == 0 && q.act_off < 0.02f && q.level_off < 0.12f + 1.5f * L.loss && q.wrong_way <= (L.loss > 0.1f ? 4u : 0u), line);
            std::snprintf(line, sizeof line, "... and look it, in all but %zu; each swing, dodge, throw and flinch is begun once (%zu of %zu: %s), and the stagger (%d); never put anywhere (%d)", q.wrong_look,
                          q.begun.size(), right.size(), begun.c_str(), q.staggers, q.cuts);
            check(q.wrong_look == 0 && (L.loss > 0.1f ? q.begun.size() <= right.size() && q.begun.size() + 1 >= right.size() : q.begun == right) && q.staggers == 1 && q.cuts == 0, line);
        }
    }

    // They die, and wake somewhere else with nothing: there with nothing between, and in the
    // clothes they woke in from the first picture of it.
    for (const auto& L : lines) {
        s->link.rough(L.ping, L.loss);
        int naked_there = 0, dressed_here = 0, between = 0, there = 0;
        for (int id : {1, 2}) {
            Person p = *s->person(id);
            p.look.wears[engine::player::kWearHead] = hood;
            p.act = Act::None;
            p.speed = 0.0f;
            const float a = p.feet[0] = home[0], b = home[0] + 40.0f;
            s->feed.let_jump(id);
            for (int i = 0; i < 60 * 7; ++i) {
                if (i == 60 * 3) { p.feet[0] = b; p.look.wears[engine::player::kWearHead] = -1; s->feed.let_jump(id); }
                if (id == 1) s->people[0] = p;
                else { friends[2]->mirror.me(Server::body(p)); friends[2]->mirror.voice.look(p.look); }
                s->step(kStep);
                for (auto& f : friends) f.second->mirror.update(float(kStep));
                pic.update(float(kStep), float(s->t));
                if (i < 60 * 2) continue;
                for (const engine::server::Person& c : pic.people.all()) {
                    if (c.id != id) continue;
                    const bool at_a = std::fabs(c.at[0] - a) < 0.1f, at_b = std::fabs(c.at[0] - b) < 0.1f, dressed = c.is.wears[engine::player::kWearHead] >= 0;
                    between += !at_a && !at_b ? 1 : 0;
                    naked_there += at_a && !dressed ? 1 : 0;
                    dressed_here += at_b && dressed ? 1 : 0;
                    there += at_b ? 1 : 0;
                }
            }
        }
        std::snprintf(line, sizeof line, "%s, one who dies wakes forty metres off with nothing: seen between in %d pictures, undressed where they fell in %d and dressed where they woke in %d, of %d there", L.name, between, naked_there, dressed_here, there);
        check(between == 0 && there > 200 && naked_there + dressed_here <= int(60.0f * (L.ping > 0.0f ? L.slack : 0.0f)) + 1, line);
    }
    // What the host is told that cannot be is refused, and somebody who leaves is gone.
    {
        s->link.rough(0.0f, 0.0f);
        Request q;
        q.ask = Ask::Look;
        q.person.there = true;
        q.person.wears[engine::player::kWearHead] = axe;
        Answer a;
        s->link.ask(2, q, [&](const Answer& r) { a = r; });
        const bool hat = !a.ok;
        q.person.wears[engine::player::kWearHead] = -1;
        q.person.hand = 60000;
        s->link.ask(2, q, [&](const Answer& r) { a = r; });
        check(hat && !a.ok && s->looks.all[2].is.hand != 60000, "an axe for a hat and a tool that is none are refused");
        std::vector<std::string> how;
        const float at[2] = {home[0], home[1]};
        for (int i = 0; i < 60; ++i) { s->step(kStep); friends[3]->mirror.update(float(kStep)); }
        const size_t n = differences(s->stores(), friends[3]->stores, at, 100.0f, 4, how);
        std::snprintf(line, sizeof line, "what is known of everybody is the same at the host's and elsewhere (%zu differ%s%s), %zu of them", n, how.empty() ? "" : ": ", how.empty() ? "" : how[0].c_str(), friends[3]->looks.all.size());
        check(n == 0 && friends[3]->looks.all.size() == 3, line);
        s->feed.leave(2);
        s->people.erase(s->people.begin() + 1);
        for (int i = 0; i < 60; ++i) { s->step(kStep); friends[3]->mirror.update(float(kStep)); pic.update(float(kStep), float(s->t)); }
        bool still = false;
        for (const engine::server::Person& c : pic.people.all()) still = still || c.id == 2;
        check(!still && !friends[3]->looks.all.count(2), "one who leaves is not there any more");
    }
}

// WHAT A PLAYER ASKS FOR (link.h, host.h): the bytes, somebody who does each thing
// there is to ask -- through memory, and over a bad line -- and everything that is
// to be refused.
// The two to the last field, whatever `ask` makes of them: the host set nothing that
// is not sent, or somebody alone would be told what nobody else is.
bool all_of_it(const engine::server::Answer& a, const engine::server::Answer& b) {
    if (a.gives.size() != b.gives.size()) return false;
    for (size_t i = 0; i < a.gives.size(); ++i)
        if (a.gives[i].item != b.gives[i].item || a.gives[i].count != b.gives[i].count || a.gives[i].wear != b.gives[i].wear) return false;
    return a.ask == b.ask && a.id == b.id && a.ok == b.ok && a.why == b.why && a.target == b.target && a.died == b.died && a.sneak == b.sneak &&
           a.npc == b.npc && a.through == b.through && a.result == b.result && a.piece == b.piece && a.hits == b.hits && a.need == b.need &&
           a.wood == b.wood && a.need_tier == b.need_tier && a.stage == b.stage && a.tree == b.tree && a.gone == b.gone && a.left == b.left &&
           a.whole == b.whole && a.broken == b.broken && a.voxels == b.voxels && a.held == b.held && a.by == b.by && a.lit == b.lit;
}

// A BLOW AT SOMEBODY AT ANOTHER MACHINE is theirs to judge (decision 4): the host's
// creature strikes and waits, they see it land and say what it met, and the host does
// what follows from that. The same of a tree that comes down on them, which nobody is asked.
// THE RULES OF PLAY WITH OTHERS (decision 9): the night, what friends point out, and how much
// tougher a creature is for each of them.
void company_test(const std::function<void(bool, const char*)>& check) {
    using namespace engine::server;
    char line[600];
    std::string err;
    std::unique_ptr<Server> s(new Server);
    if (!s->open(0, err)) { check(false, err.c_str()); return; }
    s->clock.set(12.0 * 3600.0);
    s->world.set_game_time(s->clock.seconds());
    s->sim.table.spawns.clear();
    s->settle();
    Simulation& S = s->sim;
    const float home[2] = {s->people[0].feet[0], s->people[0].feet[2]};
    auto step = [&](int n) { for (int i = 0; i < n; ++i) s->step(kStep); };

    // How many it takes.
    bool half = true;
    for (int n = 1; n <= 8; ++n) half = half && 2 * Night::wanted(n) >= n && 2 * (Night::wanted(n) - 1) < n;
    check(half && Night::wanted(2) == 1 && Night::wanted(3) == 2, "the night passes with half of them in bed: 1 of 2, 2 of 3, 2 of 4");

    const float rot[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    uint32_t beds[2];
    for (int i = 0; i < 2; ++i) {
        const float x = home[0] + 2.0f + 2.0f * float(i), at[3] = {x, s->world.ground_below(x, home[1], s->people[0].feet[1] + 4.0f), home[1]};
        beds[i] = s->builds.place(s->pieces.find("bed"), at, rot, s->clock.seconds(), true);
    }
    for (int id = 2; id <= 4; ++id) {
        Person p;
        p.id = id;
        s->stand(p, home[0] + float(id), home[1] + 1.5f);
        s->people.push_back(p);
    }
    bool dark = true;
    int woke = 0;
    s->host.can_sleep = [&](uint32_t) { return dark; };
    s->host.woke = [&](int, const float*) { ++woke; };
    std::map<int, std::vector<Event> > told;
    std::vector<std::pair<int, float> > pinged;
    s->host.pinged = [&](int id, const float at[3]) { pinged.push_back(std::make_pair(id, at[0])); };
    auto wants = [&](int id, uint32_t bed, const float* at = nullptr) {
        const Person& p = *s->person(id);
        Request q = s->asking(p, Ask::Sleep);
        q.target = bed;
        const engine::build::Placed* b = s->builds.find(bed);
        for (int k = 0; k < 3; ++k) q.point[k] = at ? at[k] : b ? b->pos[k] : p.feet[k];
        return q;
    };
    for (const auto& L : {std::pair<float, float>(0.0f, 0.0f), std::pair<float, float>(0.15f, 0.2f)}) {
        s->link.rough(L.first, L.second);
        Night& N = s->host.night;
        N.clear();
        Why why = Why::None;
        int back = 0;
        auto ask = [&](int id, uint32_t bed, const float* at = nullptr) {
            back = 0;
            s->link.ask(id, wants(id, bed, at), [&](const Answer& a) { why = a.why; ++back; });
            for (int i = 0; i < 600 && !back; ++i) step(1);
            return back == 1 ? why : Why::kCount;
        };
        const float far_off[3] = {home[0] + 40.0f, s->people[0].feet[1], home[1]};
        const uint32_t bench = s->builds.place(s->pieces.find("workbench"), s->people[0].feet, rot, s->clock.seconds(), true);
        dark = false;
        const Why by_day = ask(2, beds[0]);
        dark = true;
        const Why nothing = ask(2, 999999), no_bed = ask(2, bench), away = ask(2, beds[0], far_off);
        s->builds.remove(bench);
        const bool none = N.abed() == 0;
        const Why first = ask(2, beds[0]), same = ask(3, beds[0]);
        std::snprintf(line, sizeof line, "%s: a bed by day is %s, no bed %s, a bench %s, one lain in far off %s, somebody else's %s", L.second > 0.0f ? "at 150 ms and 20% loss" : "through memory",
                      why_text(by_day), why_text(nothing), why_text(no_bed), why_text(away), why_text(same));
        check(by_day == Why::Refused && nothing == Why::NotThere && no_bed == Why::NotThere && away == Why::OutOfReach && none && first == Why::None && same == Why::Taken && N.lies(2), line);
        // One of four is not half; two are.
        bool goes = false;
        for (int i = 0; i < 120; ++i) goes = N.update(float(kStep), 4, false) || goes;
        const bool one = !goes && !N.passing();
        ask(3, beds[1]);
        N.update(float(kStep), 4, false);
        const bool begun = N.passing();
        const Why late = ask(4, beds[0]);
        ask(3, 0);                                    // up again, too late
        int frames = 0, times = 0;
        for (; frames < 300; ++frames) { step(1); if (N.update(float(kStep), 4, false)) { ++times; if (times == 1) goes = true; } }
        std::snprintf(line, sizeof line, "... one of four in bed waits, two are enough; it goes once (%d), whoever gets up as it does, and all are up", times);
        check(one && begun && late == Why::NotReady && goes && times == 1 && N.abed() == 0 && !N.passing(), line);
        // Getting up, dying, leaving and the dawn all end it.
        ask(2, beds[0]);
        const bool in = N.lies(2);
        ask(2, 0);
        const bool out = !N.lies(2);
        ask(2, beds[0]);
        s->link.settle();
        s->host.forget(2);
        const bool gone = !N.lies(2);
        s->link.forget(2);
        ask(3, beds[1]);
        N.update(float(kStep), 4, true);
        check(in && out && gone && N.abed() == 0, "... getting up, leaving and the dawn each empty a bed");
        s->link.forget(3);
        s->link.forget(4);
    }
    // One of two leaves while the other lies there: he is all there is, and half of that.
    {
        Night N;
        N.lie(1, 5);
        const bool waits = !N.update(0.1f, 3, false) && !N.passing();
        N.update(0.1f, 2, false);
        check(waits && N.passing(), "with one of three in bed, and one of the others gone, it passes");
    }
    // Pointing something out, with a point that is no place refused before it is a message.
    {
        s->link.rough(0.0f, 0.0f);
        pinged.clear();
        Request q = s->asking(*s->person(4), Ask::Ping);
        q.point[0] = 123.0f;
        s->link.ask(4, q, nullptr);
        q.point[0] = 1.0e9f;
        bool refused = false;
        s->link.ask(4, q, [&](const Answer& a) { refused = !a.ok; });
        check(pinged.size() == 1 && pinged[0].first == 4 && pinged[0].second == 123.0f && refused, "what one points out is told once, and nowhere is refused");
    }
    // TOUGHER for each of them near: the same blow, by how many stand by.
    {
        const engine::mobs::CreatureTable& T = S.table;
        const int satyr = T.find("satyr");
        const float spot[2] = {home[0] + 6.0f, home[1]};
        float of[5] = {0, 0, 0, 0, 0}, burn[5] = {0, 0, 0, 0, 0};
        for (int n = 1; n <= 4; ++n) {
            for (Person& p : s->people) s->stand(p, p.id <= n ? home[0] + float(p.id) : home[0] + 6.0f + T.company_m + 5.0f, home[1]);
            const float at[3] = {spot[0], s->world.ground_below(spot[0], spot[1], s->people[0].feet[1] + 6.0f), spot[1]};
            auto fresh = [&] { const uint32_t id = S.creatures.spawn_at(satyr, at, 0.0f, s->clock.seconds()); S.creatures.find_live(id)->health = 1000.0f; return id; };
            uint32_t id = fresh();
            Simulation::Strike q;
            q.id = id;
            q.damage = 50.0f;
            S.strike(q);
            of[n] = 1000.0f - S.creatures.find_live(id)->health;
            S.creatures.remove(id);
            id = fresh();
            float builds[engine::kConditions] = {0, 0};
            builds[engine::kBleeding] = 1000.0f;
            S.afflict(*S.creatures.find_live(id), builds, 1.0f, 0);
            for (int i = 0; i < 60; ++i) S.step_conditions(float(kStep));
            burn[n] = 1000.0f - S.creatures.find_live(id)->health;
            S.creatures.remove(id);
        }
        bool right = of[1] > 0.0f && burn[1] > 0.0f;
        for (int n = 2; n <= 4; ++n)
            right = right && std::fabs(of[n] * (1.0f + T.tougher * float(n - 1)) - of[1]) < 0.01f && std::fabs(burn[n] * (1.0f + T.tougher * float(n - 1)) - burn[1]) < 0.01f;
        std::snprintf(line, sizeof line, "a blow of 50 does a satyr %.1f with one player near, %.1f with two, %.1f with three, %.1f with four; bleeding %.2f, %.2f, %.2f, %.2f; those over %.0f m off count for nothing",
                      double(of[1]), double(of[2]), double(of[3]), double(of[4]), double(burn[1]), double(burn[2]), double(burn[3]), double(burn[4]), double(T.company_m));
        check(right, line);
    }
}

void judged_test(const std::function<void(bool, const char*)>& check) {
    using namespace engine::server;
    using engine::TreeFelling;
    using Combat = engine::mobs::Combat;
    using Met = Combat::Met;
    char line[600];
    std::string err;
    std::unique_ptr<Server> s(new Server);
    if (!s->open(0, err)) { check(false, err.c_str()); return; }
    s->clock.set(12.0 * 3600.0);
    s->world.set_game_time(s->clock.seconds());
    s->world.set_rain(0.0f);
    s->sim.table.spawns.clear();
    s->settle();
    Simulation& S = s->sim;
    S.watched = true;
    const float home[2] = {s->people[0].feet[0], s->people[0].feet[2]};
    // The host is there, and neither seen nor heard.
    s->people[0].visibility = s->people[0].level_db = 0.0f;
    Person two;
    two.id = 2;
    two.elsewhere = two.judges = true;
    two.look.there = true;
    s->stand(two, home[0] + 6.0f, home[1]);
    s->people.push_back(two);
    Friend f;
    if (!f.open(*s, 2, err)) { check(false, err.c_str()); return; }
    Picture pic;
    pic.init(f.stores, f.mirror);
    pic.drops.set_tuning(s->items.drops);
    const auto arrives = s->link.on_event;
    std::vector<std::string> said;
    s->link.on_event = [&](int id, const Event& e) { if (e.tell == Tell::Said) said.push_back(e.text); else if (id == 2) f.mirror.hear(e); else arrives(id, e); };
    const auto up = s->link.on_places;
    s->link.on_places = [&](int id, bool from_them, const Places& p) { if (from_them) up(id, from_them, p); else if (id == 2) f.mirror.hear(p); };
    s->feed.join(2);
    std::function<void()> look;
    auto step = [&](int n) {
        for (int i = 0; i < n; ++i) {
            f.mirror.me(Server::body(two));
            f.mirror.voice.look(two.look);
            s->step(kStep);
            f.world.stream_trees(home[0], home[1], 96.0f, false);
            f.mirror.update(float(kStep));
            pic.update(float(kStep), float(s->t));
            if (look) look();
        }
    };
    f.world.stream_trees(home[0], home[1], 96.0f, true);
    step(240);
    check(f.mirror.whole(), "somebody at another machine has joined, and has it all");
    const engine::mobs::CreatureKind& K = S.table.kinds[size_t(S.table.find("satyr"))];
    const int shield = s->items.find("wooden_shield") >= 0 ? s->items.find("wooden_shield")
                                                           : [&] { for (int i = 0; i < s->items.size(); ++i) if (s->items[i].wear.shield.has) return i; return -1; }();
    auto put = [&](float dx, float dz, float health) {
        const float x = two.feet[0] + dx, z = two.feet[2] + dz;
        const float at[3] = {x, s->world.ground_below(x, z, s->world.ground().height(x, z) + 2.0f), z};
        const uint32_t id = S.creatures.spawn_at(S.table.find("satyr"), at, 0.0f, s->clock.seconds());
        S.creatures.find_live(id)->health = health;
        return id;
    };
    auto judge = [&](uint64_t id, uint64_t serial, Met met, int item, int player = 2) {
        Request q = s->asking(two, Ask::Judge);
        q.target = id;
        q.serial = serial;
        q.by = uint8_t(met);
        q.item = item;
        q.player = player;
        return q;
    };
    const struct { const char* name; float ping, loss; } lines[] = {{"through memory", 0.0f, 0.0f}, {"at 150 ms and 2% loss", 0.15f, 0.02f}, {"at 150 ms and 20% loss", 0.15f, 0.20f}};
    for (const auto& L : lines) {
        s->link.rough(L.ping, L.loss);
        step(60);
        const uint32_t satyr = put(3.0f, 2.0f, 5000.0f);
        const uint64_t serial = S.creatures.find_live(satyr)->serial;
        const Simulation::Tally was = S.tally;
        struct { int seen = 0, at_them = 0, found = 0, ok = 0, late = 0, back = 0, said[4] = {0, 0, 0, 0}; double longest = 0.0; } J;
        // One of each by turns, and what the host makes of it.
        look = [&] {
            for (size_t i = 0; i < pic.mobs().size(); ++i) {
                const Picture::Body& b = pic.bodies()[i];
                const engine::mobs::Mob& m = pic.mobs()[i];
                if (!b.landed || m.serial != serial) continue;
                ++J.seen;
                J.at_them += b.at == 2 ? 1 : 0;
                float d = 0.0f;
                J.found += Combat::finds(K, m.pos, m.yaw, b.from, b.yaw0, two.feet, 1.2f, d) ? 1 : 0;
                const Met met = Met(J.seen % 4);
                ++J.said[int(met)];
                const double t0 = s->t;
                s->link.ask(2, judge(m.id, m.serial, met, met == Met::Parry ? shield : -1), [&J, &s, t0](const Answer& a) {
                    ++J.back;
                    ++(a.ok ? J.ok : J.late);
                    J.longest = (std::max)(J.longest, s->t - t0);
                });
            }
        };
        const uint64_t landed = S.combat.blows_landed(), missed = S.combat.blows_missed();
        step(60 * 24);
        S.combat.drop_swing(satyr);
        for (int i = 0; i < 90; ++i) { S.combat.drop_swing(satyr); step(1); }
        const engine::mobs::Minds::Mind* mind = S.minds.mind(satyr);
        uint64_t met[4], heard = 0, all = 0;
        for (int k = 0; k < 4; ++k) { met[k] = S.tally.met[k] - was.met[k]; all += met[k]; heard += mind ? mind->blows_met[k] : 0; }
        const uint64_t unheard = S.tally.unanswered - was.unanswered;
        std::snprintf(line, sizeof line, "%s: a satyr strikes %llu times, %d seen to land, %d of them in reach of where they stand; they say %d missed, %d hit, %d met a guard, %d were parried, answered in %.2f s at most", L.name,
                      static_cast<unsigned long long>(all), J.seen, J.found, J.said[0], J.said[1], J.said[2], J.said[3], J.longest);
        check(all >= 6 && J.seen >= int(all) - (L.loss > 0.1f ? 2 : 0) && J.seen <= int(all) + 1 && J.at_them == J.seen && J.found == J.seen && J.back == J.seen, line);
        std::snprintf(line, sizeof line, "... and that is what the host has: %llu, %llu, %llu and %llu, with %llu nobody was heard of in time; its script is told of all %llu; %llu landed and %llu missed",
                      static_cast<unsigned long long>(met[0]), static_cast<unsigned long long>(met[1]), static_cast<unsigned long long>(met[2]), static_cast<unsigned long long>(met[3]),
                      static_cast<unsigned long long>(unheard), static_cast<unsigned long long>(heard), static_cast<unsigned long long>(S.combat.blows_landed() - landed),
                      static_cast<unsigned long long>(S.combat.blows_missed() - missed));
        bool same = J.late == int(unheard) || L.loss > 0.1f;
        for (int k = 1; k < 4; ++k) same = same && (int(met[k]) == J.said[k] || L.loss > 0.1f);
        check(same && heard == all && unheard <= (L.loss > 0.1f ? 3u : 0u) && S.combat.blows_missed() - missed == met[0] && S.combat.waiting() == 0, line);
        std::snprintf(line, sizeof line, "... %llu parries throw it off balance %llu times", static_cast<unsigned long long>(met[3]), static_cast<unsigned long long>(S.tally.staggers - was.staggers));
        check(met[3] >= 1 && S.tally.staggers - was.staggers == met[3], line);

        // Thrown off balance before it lands, it never does, and nobody is asked.
        J = {};
        const uint64_t before = S.tally.met[0] + S.tally.met[1] + S.tally.met[2] + S.tally.met[3];
        int knocked = 0;
        for (int i = 0; i < 60 * 30 && knocked < 4; ++i) {
            step(1);
            if (S.combat.windup_left(satyr) <= 0.0f || S.combat.windup_left(satyr) > 0.03f + 0.05f * float(knocked)) continue;
            Simulation::Strike q;
            q.id = satyr;
            q.damage = 1.0f;
            q.poise = 1.0e4f;
            q.dir[0] = 1.0f;
            const uint64_t had = S.tally.staggers;
            S.strike(q);
            knocked += S.tally.staggers > had ? 1 : 0;
        }
        for (int i = 0; i < 60; ++i) { S.combat.drop_swing(satyr); step(1); }
        std::snprintf(line, sizeof line, "... staggered as it was about to land %d times: %d seen to land, and %llu judged", knocked, J.seen,
                      static_cast<unsigned long long>(S.tally.met[0] + S.tally.met[1] + S.tally.met[2] + S.tally.met[3] - before));
        check(knocked == 4 && J.seen <= (L.loss > 0.1f ? 1 : 0) && S.tally.met[0] + S.tally.met[1] + S.tally.met[2] + S.tally.met[3] == before, line);

        // Nobody says anything: a miss after a second, and a word after that is nobody's.
        look = nullptr;
        const uint64_t quiet = S.tally.unanswered;
        for (int i = 0; i < 60 * 8 && S.combat.waiting() == 0; ++i) step(1);
        const bool waits = S.combat.waiting() == 1;
        float waited = 0.0f;
        if (waits && L.ping <= 0.0f) {
            // Not another's to say, nor of another creature's, nor a parry with nothing, or with a log.
            Why no[4] = {Why::None, Why::None, Why::None, Why::None};
            auto ask = [&](const Request& q, int as, Why& w) { s->link.ask(as, q, [&w](const Answer& a) { w = a.why; }); };
            ask(judge(satyr, serial, Met::Parry, shield, 1), 1, no[0]);
            ask(judge(satyr, serial + 1, Met::Parry, shield), 2, no[1]);
            ask(judge(satyr, serial, Met::Parry, -1), 2, no[2]);
            ask(judge(satyr, serial, Met::Parry, s->items.find("wood")), 2, no[3]);
            check(no[0] == Why::NotThere && no[1] == Why::NotThere && no[2] == Why::Refused && no[3] == Why::Refused && S.combat.waiting() == 1,
                  "another player's word, one of another creature and a parry with nothing are refused, and it goes on waiting");
        }
        for (; waited < 3.0f && S.combat.waiting() > 0; waited += float(kStep)) step(1);
        Answer late;
        bool got = false;
        s->link.ask(2, judge(satyr, serial, Met::Body, -1), [&](const Answer& a) { late = a; got = true; });
        for (int i = 0; i < 300 && !got; ++i) step(1);
        std::snprintf(line, sizeof line, "... with no word of one it has missed after %.2f s, and a word after that is refused (%s)", double(waited), why_text(late.why));
        check(waits && S.tally.unanswered == quiet + 1 && waited > 0.9f && waited < 1.05f && got && late.why == Why::NotThere, line);
        S.creatures.remove(satyr);
        S.combat.clear();
        step(30);
    }

    // --- what is built in its way ---
    s->link.rough(0.0f, 0.0f);
    {
        const uint32_t satyr = put(1.9f, 0.0f, 5000.0f);
        const uint64_t serial = S.creatures.find_live(satyr)->serial;
        const float turn[4] = {0.0f, 0.70710678f, 0.0f, 0.70710678f}, at[3] = {two.feet[0] + 1.0f, two.feet[1] - 0.1f, two.feet[2]};
        const uint32_t wall = s->builds.place(s->pieces.find("wood_wall_2x2"), at, turn, 0.0, true);
        const float whole = s->builds.find(wall)->health;
        S.creatures.find_live(satyr)->yaw = -1.5707963f;
        S.combat.begin(*S.creatures.find_live(satyr), 0, 2);
        for (int i = 0; i < 120 && S.combat.waiting() == 0; ++i) step(1);
        const float waits = s->builds.find(wall) ? s->builds.find(wall)->health : 0.0f;
        s->link.ask(2, judge(satyr, serial, Met::Missed, -1), nullptr);
        const float after = s->builds.find(wall) ? s->builds.find(wall)->health : 0.0f;
        std::snprintf(line, sizeof line, "a blow that missed them is taken by the wall between, and not before they have said so: %.0f, %.0f, %.0f", double(whole), double(waits), double(after));
        check(waits == whole && after < whole, line);
        s->builds.remove(wall);
        S.creatures.remove(satyr);
        S.combat.clear();
    }

    // --- a line for them to read ---
    {
        Event e;
        e.tell = Tell::Said;
        e.text = sendable("The rain puts out the campfire\n\x01" + std::string(400, 'x'), kMaxSaid);
        s->link.rough(0.15f, 0.02f);
        s->link.tell(2, e);
        step(120);
        check(said.size() == 1 && said[0] == e.text && said[0].size() == kMaxSaid && said[0].compare(0, 30, "The rain puts out the campfire") == 0, "a line to read reaches them, as long as one may be and with nothing in it that cannot be shown");
    }

    // --- the host saves, and so do they, as of the same moment (decision 8) ---
    // Wood goes from their bag to the ground and out of floors into the bag, as fast as it can be
    // asked for, and the host saves in the midst of it: what is in his world then and what they
    // keep is all there ever was, whatever the line does.
    for (const auto& L : lines) {
        s->link.rough(L.ping, L.loss);
        const int wood = s->items.find("wood"), floor = s->pieces.find("wood_floor_2x2"), recipe = S.recipe_of(floor);
        int each = 0;
        for (const auto& c : (*S.recipes)[recipe].cost) if (s->items.find(c.item) == wood) each += c.count;
        std::vector<uint32_t> floors;
        const float turn[4] = {0, 0, 0, 1};
        for (int i = 0; i < 60; ++i) {
            const float at[3] = {two.feet[0] + float(i % 3) - 1.0f, two.feet[1] + 0.2f * float(i / 3) * 0.1f, two.feet[2] + 1.0f};
            floors.push_back(s->builds.place(floor, at, turn, 0.0, false));
        }
        auto lies = [&] {
            int n = 0;
            for (const engine::Drops::Drop& d : s->world.drops().drops()) if (d.item == "wood" && !d.gib) n += d.count;
            for (uint32_t id : floors) n += s->builds.find(id) ? each : 0;
            return n;
        };
        int bag = 100, off = 0, kept = 0, waiting = 0;
        const int all = lies() + bag;
        std::vector<int> worlds;
        const auto told = s->link.on_event;
        s->link.on_event = [&](int id, const Event& e) {
            if (e.tell != Tell::Save) { told(id, e); return; }
            int mine = bag;
            s->link.waiting(2, [&](const Request& q) { ++waiting; if (q.ask == Ask::SetDown) mine += q.stacks[0].count; });
            off += std::abs(worlds[size_t(kept)] + mine - all);
            ++kept;
        };
        size_t next = 0;
        for (int i = 0; i < 60 * 14; ++i) {
            if (i % 9 == 0 && next < floors.size()) {
                Request q = s->asking(two, Ask::TakeDown);
                q.target = floors[next++];
                s->link.ask(2, q, [&](const Answer& a) { for (const Stack& k : a.gives) if (k.item == wood) bag += k.count; });
            }
            if (i % 7 == 3 && bag > 0 && i < 60 * 9) {
                Request q = s->asking(two, Ask::SetDown);
                q.stacks.push_back({wood, 1, 0.0f});
                for (int k = 0; k < 3; ++k) q.point[k] = two.feet[k];
                --bag;
                s->link.ask(2, q, [&](const Answer& a) { bag += a.ok ? 0 : 1; });
            }
            // Further apart than the worst of the lines takes to make good.
            if (i % 120 == 60 && i < 60 * 9) {
                Event e;
                e.tell = Tell::Save;
                e.upto = s->host.done(2);
                worlds.push_back(lies());
                s->link.tell(2, e);
            }
            step(1);
        }
        s->link.on_event = told;
        std::snprintf(line, sizeof line, "%s: the host saves %d times while they carry wood about, and they %d; %d of %d pieces of wood are in both or in neither (%d asks were on their way)", L.name,
                      int(worlds.size()), kept, off, all, waiting);
        check(kept == int(worlds.size()) && kept > 3 && off == 0 && bag + lies() == all && (L.ping <= 0.0f || waiting > 0), line);
        s->link.rough(0.0f, 0.0f);
        for (uint32_t id : floors) if (s->builds.find(id)) s->builds.remove(id);
        s->world.drops().clear();
        step(30);
    }

    // --- a tree comes down on them ---
    for (const auto& L : lines) {
        s->link.rough(L.ping, L.loss);
        step(60);
        std::vector<TreeInstance> near_by;
        for (const TreeInstance& t : s->world.tree_field().standing()) {
            const float d = std::hypot(t.x - home[0], t.z - home[1]);
            if (d > 8.0f && d < 60.0f && t.height > 9.0f) near_by.push_back(t);
        }
        std::sort(near_by.begin(), near_by.end(), [&](const TreeInstance& a, const TreeInstance& b) { return std::hypot(a.x - home[0], a.z - home[1]) < std::hypot(b.x - home[0], b.z - home[1]); });
        float host = 0.0f, theirs = 0.0f, beside = 0.0f;
        int tried = 0;
        for (const TreeInstance& t : near_by) {
            if (host > 0.0f || ++tried > 8) break;
            float q[4];
            engine::tree_standing_rotation(t, q);
            float lean[3] = {2.0f * (q[0] * q[1] - q[2] * q[3]), 0.0f, 2.0f * (q[1] * q[2] + q[0] * q[3])};
            const float l = std::hypot(lean[0], lean[2]);
            if (l < 1e-4f) continue;
            const float out = 0.6f * t.height;
            s->stand(two, t.x + lean[0] / l * out, t.z + lean[2] / l * out);
            s->feed.let_jump(2);
            step(90);
            host = theirs = 0.0f;
            S.felling.fell_toward(t.id, lean, false);
            for (int i = 0; i < 60 * 6; ++i) {
                TreeFelling::Body b;
                b.player = 2;
                for (int k = 0; k < 3; ++k) b.feet[k] = two.feet[k];
                // ... and somebody ten metres to one side.
                TreeFelling::Body c = b;
                c.player = 3;
                c.feet[0] += 10.0f * lean[2] / l;
                c.feet[2] -= 10.0f * lean[0] / l;
                f.felling.set_players({b, c});
                s->felled_on = 0.0f;
                step(1);
                host += s->felled_on;
                f.felling.fall_on(pic.falling());
                for (const TreeFelling::PlayerHit& h : f.felling.player_hits()) (h.player == 2 ? theirs : beside) += h.damage;
                f.felling.clear_player_hits();
            }
        }
        std::snprintf(line, sizeof line, "%s: a tree comes down on them (the %dth tried) for %.0f as the host has it and %.0f as they see it, and for %.0f on somebody beside it", L.name, tried, double(host), double(theirs), double(beside));
        check(host > 0.0f && std::fabs(theirs - host) < (L.loss > 0.1f ? 0.5f : 0.3f) * host && beside <= 0.0f, line);
    }
}

void messages_test(const std::function<void(bool, const char*)>& check) {
    using namespace engine::server;
    using engine::Drops;
    char line[400];
    std::string err;

    // --- the bytes ---
    std::vector<Message> samples;
    for (int k = 0; k < int(Ask::kCount); ++k) {
        Message m;
        Request& q = m.request;
        q.ask = Ask(k);
        q.player = 3;
        q.id = 70000u + uint32_t(k);
        q.target = 0x123456789Aull;
        q.serial = 77;
        q.piece = q.thrown = q.fill = (k & 1) != 0;
        for (int i = 0; i < 3; ++i) { q.from[i] = 10.5f * float(i + 1); q.point[i] = -7.25f * float(i); q.hit[i] = 0.1f * float(i); }
        q.damage = 18.3f;
        q.builds[0] = 6.0f;
        q.poise = 14.0f;
        q.sneak_mult = 6.0f;
        q.tier = 2;
        q.radius = 0.5f;
        q.type = 9;
        q.turn[0] = 0.6f;
        q.turn[1] = -0.8f;
        q.item = 21;
        q.slot = 3;
        q.into = 9;
        q.count = 1;
        q.by = 2;
        q.stacks = {{4, 50, 0.0f}, {7, 1, 0.625f}};
        q.name = "hermit_copper";
        q.known.who = 0xFEDCBA9876543210ull;
        q.known.upto = 41;
        q.known.last = true;
        q.known.held = {3, 299, 7};
        q.known.sites = {{77, uint8_t(5)}, {4000000000u, uint8_t(2)}};
        for (int i = 1; i < 4; ++i) {
            Tale t;
            t.deed = Deed::Note;
            t.name = "told.hermit" + std::to_string(i);
            t.is = uint8_t(i);
            if (i == Tale::Number) t.num = 2550136832.0;
            if (i == Tale::Text) t.text = "Dionysus";
            if (i == Tale::Yes) t.num = 1.0;
            q.known.notes.push_back(t);
        }
        q.person = one_look();
        q.when = 99.125;
        q.wear = 0.375f;
        for (int i = 0; i < 3; ++i) { q.vel[i] = 11.5f * float(i - 1); q.spin[i] = 2.25f * float(i); }
        q.rot[1] = 0.6f;
        q.rot[3] = 0.8f;
        samples.push_back(m);
        if (q.ask == Ask::Hold) { m.request.count = 0; samples.push_back(m); }      // and given back
        Message r;
        r.kind = Kind::Answer;
        r.answer.ask = Ask(k);
        r.answer.id = 9;
        r.answer.ok = true;
        r.answer.result = 1;
        r.answer.need_tier = 2;
        r.answer.left = 12.5f;
        r.answer.whole = 80.0f;
        r.answer.gives = {{11, 3, 0.25f}};
        r.answer.died = r.answer.sneak = r.answer.npc = r.answer.piece = r.answer.gone = r.answer.held = r.answer.again = r.answer.lit = true;
        r.answer.through = 0.8f;
        r.answer.tree = 77;
        r.answer.stage = 1;
        r.answer.hits = 4;
        r.answer.need = 9;
        r.answer.wood = 6;
        r.answer.broken = 2;
        r.answer.voxels = 27;
        r.answer.target = 501;
        r.answer.by = 3;
        samples.push_back(r);
    }
    {
        Message e;
        e.kind = Kind::Events;
        e.first = 5;
        for (const Event& k : one_of_each()) { e.events.assign(1, k); samples.push_back(e); }
        e.events = one_of_each();
        samples.push_back(e);
        Message a;
        a.kind = Kind::Ack;
        a.ack = 5;
        a.ahead = {9, 40};
        samples.push_back(a);
        a = Message();
        a.kind = Kind::Amiss;
        a.what = What::Ore;
        a.keys = {3, 0x123456789Aull};
        samples.push_back(a);
        a = Message();
        a.kind = Kind::Places;
        a.places.tick = 700;
        a.places.when = 123.4567;
        a.places.all = one_of_each_place();
        samples.push_back(a);
    }
    bool kept = false;
    one_of_each_place(&kept);
    check(kept, "a place is sent to a quarter of a centimetre, with everything the body is doing");
    size_t round = 0, cut = 0, cuts = 0, longest = 0, extra = 0, other = 0;
    std::vector<std::vector<uint8_t> > wire;
    for (const Message& m : samples) {
        std::vector<uint8_t> b, c;
        Message back;
        const bool ok = encode(m, b) && decode(b.data(), b.size(), back) && encode(back, c) && b == c && back.kind == m.kind &&
                        same_request(m.request, m.kind == Kind::Request ? back.request : m.request) &&
                        same_answer(m.answer, m.kind == Kind::Answer ? back.answer : m.answer) &&
                        back.first == m.first && back.events.size() == m.events.size() &&
                        std::equal(m.events.begin(), m.events.end(), back.events.begin(), [](const Event& x, const Event& y) { return all_of_it(x, y); }) &&
                        back.places.tick == m.places.tick && back.places.when == m.places.when && back.places.all.size() == m.places.all.size() &&
                        std::equal(m.places.all.begin(), m.places.all.end(), back.places.all.begin(), [](const Place& x, const Place& y) { return all_of_it(x, y); }) &&
                        back.ack == m.ack && back.ahead == m.ahead && back.what == m.what && back.keys == m.keys;
        round += ok ? 1 : 0;
        longest = (std::max)(longest, b.size());
        for (size_t n = 0; n < b.size(); ++n) { ++cuts; cut += decode(b.data(), n, back) ? 0 : 1; }
        c = b;
        c.push_back(0);
        extra += decode(c.data(), c.size(), back) ? 0 : 1;
        c = b;
        c[0] = uint8_t(kProtocol + 1);
        other += decode(c.data(), c.size(), back) ? 0 : 1;
        wire.push_back(b);
    }
    std::snprintf(line, sizeof line, "all %zu kinds of message read back as they were written, %zu bytes at most", samples.size(), longest);
    check(round == samples.size(), line);
    std::snprintf(line, sizeof line, "each cut short anywhere is refused (%zu of %zu), and with a byte too many, and of another version", cut, cuts);
    check(cut == cuts && extra == samples.size() && other == samples.size(), line);
    {
        // Bytes changed at random, and bytes that never were a message: whatever is
        // let in is in range all the same.
        uint64_t x = 88172645463325252ull;
        auto next = [&] { x ^= x << 13; x ^= x >> 7; x ^= x << 17; return x; };
        size_t in = 0, wrong = 0;
        for (int i = 0; i < 400000; ++i) {
            std::vector<uint8_t> b = wire[size_t(next() % wire.size())];
            if (i & 1) for (int k = int(next() % 4) + 1; k > 0; --k) b[size_t(next() % b.size())] = uint8_t(next());
            else { b.resize(size_t(next() % 200)); for (uint8_t& v : b) v = uint8_t(next()); if (!b.empty()) b[0] = kProtocol; }
            Message m;
            if (!decode(b.data(), b.size(), m)) continue;
            ++in;
            if (m.kind == Kind::Request && !valid(m.request)) ++wrong;
            for (const Event& e : m.events) wrong += event_bytes(e) > 0 ? 0 : 1;
            for (const Place& p : m.places.all) wrong += place_bytes(p) > 0 ? 0 : 1;
            for (const std::vector<Stack>* s : {&m.request.stacks, &m.answer.gives})
                for (const Stack& k : *s) wrong += s->size() <= kMaxStacks && k.item >= 0 && k.count > 0 && k.wear >= 0.0f && k.wear <= 1.0f ? 0 : 1;
        }
        std::snprintf(line, sizeof line, "of 400000 messages of rubbish %zu could be read, none with a number out of its range", in);
        check(in > 0 && wrong == 0, line);
        Message m = samples[0];
        std::vector<uint8_t> b;
        m.request.damage = std::nanf("");
        const bool nan = !encode(m, b) && !valid(m.request);
        m = samples[0];
        m.request.point[1] = 1.0e9f;
        const bool far_off = !valid(m.request);
        m = samples[0];
        m.request.dir[2] = 0.0f;
        const bool nowhere = !valid(m.request);
        m = samples[0];
        m.request.player = 0;
        check(nan && far_off && nowhere && !valid(m.request), "no number, a place off the world, a blow with no direction and player 0 are refused before they are sent");
    }

    // --- somebody who does each thing ---
    std::unique_ptr<Server> s(new Server);
    if (!s->open(0, err)) { check(false, err.c_str()); return; }
    s->clock.set(12.0 * 3600.0);
    s->world.set_game_time(s->clock.seconds());
    s->world.set_rain(0.0f);
    s->sim.table.spawns.clear();
    s->settle();
    Simulation& S = s->sim;
    const float home[2] = {s->people[0].feet[0], s->people[0].feet[2]};
    auto me = [&]() -> Person& { return s->people[0]; };
    auto item = [&](const char* id) { return s->items.find(id); };
    float took = 0.0f, slowest = 0.0f;
    // Asked, and stepped until it is answered.
    auto act = [&](const Request& q) {
        Answer got;
        bool heard = false;
        s->link.ask(q.player ? q.player : 1, q, [&](const Answer& a) { got = a; heard = true; });
        took = 0.0f;
        for (; !heard && took < 20.0f; took += float(kStep)) s->step(kStep);
        slowest = (std::max)(slowest, took);
        if (!heard) got.why = Why::NotReady;
        return got;
    };
    auto asking = [&](Ask a, uint64_t target = 0) {
        Request q = s->asking(me(), a);
        q.target = target;
        return q;
    };
    auto go = [&](float x, float z) { s->stand(me(), x, z); };
    auto aim = [&](Request& q, float x, float y, float z) {
        q.point[0] = x; q.point[1] = y; q.point[2] = z;
        const float d[3] = {x - q.from[0], y - q.from[1], z - q.from[2]};
        const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        for (int k = 0; k < 3; ++k) q.dir[k] = d[k] / l;
    };
    auto put = [&](const char* kind, float dx, float health) {
        const float x = me().feet[0] + dx, z = me().feet[2];
        const float at[3] = {x, s->world.ground_below(x, z, me().feet[1] + 3.0f), z};
        const uint32_t id = S.creatures.spawn_at(S.table.find(kind), at, 0.0f, s->clock.seconds());
        S.creatures.find_live(id)->health = health;
        return id;
    };
    auto lying = [&](const char* what) {
        int n = 0;
        for (const Drops::Drop& d : s->world.drops().drops()) if (!d.going && !d.gib && !d.pulled && d.item == what) n += d.count;
        return n;
    };
    auto strike = [&](uint32_t id, float damage) {
        const engine::mobs::Mob* m = S.creatures.find_live(id);
        Request q = asking(Ask::StrikeCreature, id);
        q.serial = m->serial;
        aim(q, m->pos[0], m->pos[1] + 0.5f, m->pos[2]);
        q.damage = damage;
        return q;
    };
    const int fire_t = s->pieces.find("campfire"), spit_t = s->pieces.find("cooking_station"), bench_t = s->pieces.find("workbench"),
              floor_t = s->pieces.find("wood_floor_2x2"), wood = item("wood"), stone = item("stone"), mutton = item("raw_mutton"),
              pick = item("horn_pick"), axe = item("stone_axe");
    auto place = [&](int type, float dx, float dz) {
        Request q = asking(Ask::Place);
        q.type = type;
        q.point[0] = me().feet[0] + dx;
        q.point[2] = me().feet[2] + dz;
        q.point[1] = s->world.ground_below(q.point[0], q.point[2], me().feet[1] + 3.0f);
        return q;
    };
    auto by_id = [&](uint64_t id) { return s->builds.find(uint32_t(id)); };

    // Every answer the host gives from here on, against itself out of its bytes.
    std::map<Ask, int> given, short_of;
    s->host.answered = [&](const Answer& a) {
        Message m, back;
        m.kind = Kind::Answer;
        m.answer = a;
        std::vector<uint8_t> b;
        ++given[a.ask];
        if (!encode(m, b) || !decode(b.data(), b.size(), back) || !all_of_it(a, back.answer)) ++short_of[a.ask];
    };

    // Everything they are told, and whether any of it twice.
    std::map<uint32_t, int> heard;
    const auto listens = s->link.on_event;
    s->link.on_event = [&](int id, const Event& e) { ++heard[e.seq]; listens(id, e); };
    float spot = 0.0f;                                   // each time on fresh ground
    const struct { float ping, loss; const char* how; } lines[] = {
        {0.0f, 0.0f, "through memory"}, {0.15f, 0.02f, "at 150 ms and 2% loss"}, {0.15f, 0.3f, "at 150 ms and 30% loss"}};
    for (const auto& L : lines) {
        s->link.rough(L.ping, L.loss);
        slowest = 0.0f;
        int bad = 0;
        std::string wrong;
        auto want = [&](bool ok, const char* what) { if (!ok) { ++bad; wrong += std::string(wrong.empty() ? "" : "; ") + what; } };
        go(home[0] + spot, home[1]);
        spot += 14.0f;
        s->world.drops().clear();
        me().bag.clear();
        for (int i = 0; i < 30; ++i) s->step(kStep);

        // A creature: hurt once a blow, three asked at once, then one killed. A new
        // one each time, since they run.
        for (int n = 0; n < 5; ++n) {
            const uint32_t id = put("amalthea", 1.6f, 1000.0f);
            float through = 0.0f;
            int landed = 0;
            for (int k = 0; k < 2; ++k) s->link.ask(1, strike(id, 10.0f), [&](const Answer& a) { landed += a.ok ? 1 : 0; });
            const Answer a = act(strike(id, 10.0f));
            for (float t = 0.0f; t < 10.0f && s->link.waiting(); t += float(kStep)) s->step(kStep);
            landed += a.ok ? 1 : 0;
            through = a.through;
            const engine::mobs::Mob* m = S.creatures.find_live(id);
            want(landed == 3 && m && std::fabs(m->health - (1000.0f - 30.0f * through)) < 0.01f, "three blows are not three");
            S.creatures.remove(id);
        }
        const uint32_t id = put("amalthea", 1.6f, 1.0f);
        const Answer last = act(strike(id, 10.0f));
        want(last.ok && last.died && !S.creatures.find_live(id), (std::string("it did not die: ") + why_text(last.why)).c_str());
        s->world.drops().clear();

        // A tree, blow by blow until it falls.
        {
            const TreeInstance* t = nullptr;
            float best = 1.0e9f;
            for (const TreeInstance& k : s->world.tree_field().standing()) {
                const float d = std::hypot(k.x - me().feet[0], k.z - me().feet[2]);
                if (S.props.species[size_t(k.species)].hardness <= 2 && d < best) { best = d; t = &k; }
            }
            want(t != nullptr, "no tree");
            if (t) {
                const TreeInstance tree = *t;
                go(tree.x + 1.5f, tree.z);
                int blows = 0, need = 0;
                Answer a;
                while (blows < 30 && a.result != engine::TreeFelling::kChopFelled) {
                    Request q = asking(Ask::StrikeWood, tree.id);
                    aim(q, tree.x, me().feet[1] + 1.2f, tree.z);
                    q.damage = s->items.logs.chop_damage;
                    q.tier = s->items[axe].tool.tier;
                    a = act(q);
                    want(a.ok, "the axe did not bite");
                    if (!a.ok) break;
                    need = (std::max)(need, a.need);
                    ++blows;
                }
                want(blows == need && !S.felling.tree_damage(tree.id), "the tree took other than its own number of chops");
            }
            go(home[0] + spot - 14.0f, home[1]);
        }
        // A sapling: a branch a blow, then it is gone.
        {
            engine::Forage& F = s->world.forage();
            worldgen::ForageInstance plant = {};
            float best = 1.0e9f;
            for (const worldgen::ForageInstance& f : F.plants()) {
                const float d = std::hypot(f.x - me().feet[0], f.z - me().feet[2]);
                if (F.struck_kind(f.species) && F.ripe(f.id, s->clock.seconds()) && d < best) { best = d; plant = f; }
            }
            go(plant.x + 1.2f, plant.z);
            s->world.drops().clear();
            int blows = 0;
            Answer a;
            while (blows < 10 && !a.gone) {
                Request q = asking(Ask::StrikeSapling, plant.id);
                aim(q, plant.x, plant.y + 0.8f, plant.z);
                a = act(q);
                if (!a.ok) break;
                ++blows;
            }
            want(a.gone && blows == F.species(plant.species).strikes && lying("wood") == blows, "the sapling did not give a branch a blow");
        }
        // A plant picked, once.
        {
            engine::Forage& F = s->world.forage();
            worldgen::ForageInstance plant = {};
            float best = 1.0e9f;
            for (const worldgen::ForageInstance& f : F.plants()) {
                const float d = std::hypot(f.x - me().feet[0], f.z - me().feet[2]);
                if (!F.struck_kind(f.species) && F.ripe(f.id, s->clock.seconds()) && d < best) { best = d; plant = f; }
            }
            go(plant.x + 1.0f, plant.z);
            const Answer a = act(asking(Ask::PickPlant, plant.id));
            want(a.ok && a.gives.size() == 1 && !F.ripe(plant.id, s->clock.seconds()), "the plant was not picked");
            const Answer b = act(asking(Ask::PickPlant, plant.id));
            want(!b.ok && b.gives.empty(), "it was picked twice");
        }
        // Ore, to the last of it: the nearest node there is, gone to.
        {
            const std::vector<worldgen::RockKind>& kinds = s->world.ground().table().rocks.kinds;
            std::vector<worldgen::RockInstance> got;
            for (size_t k = 0; k < kinds.size(); ++k) {
                if (S.props.rock_looks[k].item.empty() || S.props.rock_looks[k].tool_tier > 1) continue;
                const int ci = int(std::floor(home[0] / kinds[k].cell)), cj = int(std::floor(home[1] / kinds[k].cell)), n = int(1500.0f / kinds[k].cell);
                worldgen::rocks_in_cells(s->world.ground().world(), s->world.ground().params(), s->world.ground().table(), int(k), ci - n, cj - n, ci + n, cj + n, got);
            }
            const worldgen::RockInstance* node = nullptr;
            float best = 1.0e9f;
            for (const worldgen::RockInstance& k : got) {
                const float d = std::hypot(k.x - home[0], k.z - home[1]);
                if (s->mining.left(k.id) >= 1.0f && d < best) { best = d; node = &k; }
            }
            want(node != nullptr, "no ore to try it on");
            if (node) {
                const worldgen::RockInstance rock = *node;
                go(rock.x, rock.z);
                s->stream(true);
                const engine::RockKindLook& l = S.props.rock_looks[size_t(rock.kind)];
                const int chunks = engine::Mining::node_chunks(l, rock.size);
                int ore = 0;
                for (int c = 0; c < chunks; ++c) ore += engine::Mining::chunk_yield(l, rock.id, c);
                go(rock.x + 0.5f * rock.size + 0.8f, rock.z);
                s->world.drops().clear();
                Answer a;
                float hit = 0.0f, whole = 0.0f;
                for (int n = 0; n < 40 && !a.gone; ++n) {
                    Request q = asking(Ask::StrikeOre, rock.id);
                    aim(q, rock.x + 0.4f * rock.size, me().feet[1] + 0.6f, rock.z);
                    q.damage = 22.0f;
                    q.tier = 1;
                    a = act(q);
                    if (!a.ok) break;
                    hit += 22.0f;
                    whole = a.whole;
                }
                want(a.gone && hit >= whole && hit < whole + 22.0f && lying(l.item.c_str()) == ore, "the node did not give its own ore");
            }
        }
        go(home[0] + spot - 14.0f, home[1]);
        s->stream(true);
        s->world.drops().clear();
        // Dug, one hole.
        {
            const float x = std::round((me().feet[0] + 1.0f) * 2.0f) * 0.5f, z = std::round((me().feet[2] - 1.0f) * 2.0f) * 0.5f;
            const float y = std::floor(s->world.ground_below(x, z, me().feet[1] + 2.0f) * 2.0f) * 0.5f;
            const uint64_t serial = s->world.dig_serial();
            Request q = asking(Ask::Dig);
            aim(q, x, y, z);
            for (int k = 0; k < 3; ++k) q.hit[k] = q.point[k];
            q.radius = 8.0f;                                    // it digs what the pick digs, whatever it says
            q.item = pick;
            const Answer a = act(q);
            want(a.ok && a.voxels > 0 && a.voxels < 100 && s->world.dig_serial() == serial + 1, "it was not dug once");
            const Answer b = act(q);
            want(b.ok && b.voxels == 0, "dug again it found more to take");
            // Past the soil, its stone made certain in the table the host goes by.
            float& chance = const_cast<float&>(s->items[pick].tool.dig_chance);
            const float was = chance;
            chance = 1.0f;
            aim(q, x, y - 1.5f, z);
            for (int k = 0; k < 3; ++k) q.hit[k] = q.point[k] + 40.0f;      // ... out of a face that is not there
            const Answer c = act(q);
            chance = was;
            want(c.ok && c.voxels > 0 && c.broken == 1 && lying("stone") == 1, "no stone came of the soil's rock, or its digger was not told");
            for (const Drops::Drop& d : s->world.drops().drops()) want(std::hypot(d.pos[0] - x, d.pos[2] - z) < 6.0f, "the stone came out nowhere near the hole");
            s->world.drops().clear();
        }
        // Built: a bench, and a floor by it, which needs one.
        {
            const size_t had = s->builds.pieces().size();
            const Answer none = act(place(floor_t, 3.0f, 0.0f));
            want(!none.ok && none.why == Why::NoStation, "a floor went down with no workbench");
            const Answer bench = act(place(bench_t, 2.0f, 2.0f));
            const Answer deck = act(place(floor_t, 3.0f, 0.0f));
            want(bench.ok && deck.ok && s->builds.pieces().size() == had + 2 && by_id(bench.target) && by_id(deck.target), "two pieces were asked for and two are not there");
            // Struck, a blow at a time.
            const engine::build::Placed* d = by_id(deck.target);
            if (d) {
                const float before = d->health;
                Request q = asking(Ask::StrikePiece, deck.target);
                aim(q, d->pos[0] - 0.9f, d->pos[1] + 0.06f, d->pos[2]);
                q.damage = 10.0f;
                const Answer a = act(q);
                want(a.ok && !a.gone && by_id(deck.target) && by_id(deck.target)->health == before - 10.0f, "the floor took other than one blow");
            }
            // Taken down, its cost back in the answer, once.
            const Answer back = act(asking(Ask::TakeDown, deck.target));
            const Answer twice = act(asking(Ask::TakeDown, deck.target));
            int got = 0, cost = 0;
            for (const Stack& k : back.gives) got += k.count;
            for (const auto& c : s->recipes[S.recipe_of(floor_t)].cost) cost += c.count;
            want(back.ok && got == cost && cost > 0 && !by_id(deck.target) && !twice.ok && twice.gives.empty(), "it did not come back whole, once");
            act(asking(Ask::TakeDown, bench.target));
        }
        // A fire fed and cooked over.
        {
            const Answer f = act(place(fire_t, 0.0f, 2.0f));
            const double now0 = s->clock.seconds();
            const float left = s->builds.fuel_left(uint32_t(f.target), now0);
            Request q = asking(Ask::Fire, f.target);
            const Answer none = act(q);
            q = asking(Ask::Fire, f.target);
            q.count = 1;
            const Answer fed = act(q);
            want(f.ok && !none.ok && none.why == Why::NoFuel && fed.ok && std::fabs(s->builds.fuel_left(uint32_t(f.target), now0) - left - 1.0f) < 0.01f, "the fire did not take one piece of wood");
            // The spit is put over it as the hammer would: it needs a bench by.
            const Answer bench = act(place(bench_t, 2.0f, 2.0f));
            Request over = place(spit_t, 0.0f, 2.0f);
            const Answer spit = act(over);
            q = asking(Ask::CookPut, spit.target);
            q.item = mutton;
            const Answer on = act(q);
            const engine::build::Placed* p = by_id(spit.target);
            int slots = 0;
            if (p) for (int k = 0; k < engine::build::Placed::kCookSlots; ++k) slots += p->cook_rule[k] >= 0 ? 1 : 0;
            want(bench.ok && spit.ok && on.ok && slots == 1, "one piece of meat did not go on");
            const Answer raw = act(asking(Ask::CookTake, spit.target));
            want(!raw.ok && raw.why == Why::NotReady, "it came off raw");
            if (p) s->builds.tick_cooking(s->pieces[spit_t].cook[size_t(s->pieces[spit_t].cook_rule("raw_mutton"))].cook_s + 1.0f);
            const Answer done = act(asking(Ask::CookTake, spit.target)), again = act(asking(Ask::CookTake, spit.target));
            want(done.ok && done.gives.size() == 1 && !again.ok, "it did not come off done, once");
            for (uint64_t k : {spit.target, bench.target, f.target}) act(asking(Ask::TakeDown, k));
        }
        // Off the ground and into the bag: all of a pile, some of one, and none.
        {
            s->world.drops().clear();
            me().bag.clear();
            const float at[3] = {me().feet[0] + 1.5f, me().feet[1] + 1.0f, me().feet[2]};
            auto pick_up = [&](uint32_t drop) {
                Request q = asking(Ask::PickUp, drop);
                q.by = 1;
                for (int k = 0; k < 3; ++k) q.point[k] = me().feet[k];
                q.point[1] += 0.94f;
                const Answer a = act(q);
                for (float t = 0.0f; t < 6.0f && (s->world.drops().pulling() || s->link.waiting()); t += float(kStep)) s->step(kStep);
                for (int i = 0; i < 40; ++i) s->step(kStep);
                return a;
            };
            me().room = 1 << 20;
            const uint32_t a = s->world.drops().add("stone", 7, at, s->clock.seconds());
            const Answer first = pick_up(a), second = pick_up(a);
            want(first.ok && !second.ok && me().bag[stone] == 7 && lying("stone") == 0, "seven stones are not seven in the bag");
            me().room = 3;
            pick_up(s->world.drops().add("stone", 5, at, s->clock.seconds()));
            want(me().bag[stone] == 10 && lying("stone") == 2, "of five, three fitted, and two do not lie there");
            me().room = 0;
            s->world.drops().clear();
            pick_up(s->world.drops().add("stone", 4, at, s->clock.seconds()));
            want(me().bag[stone] == 10 && lying("stone") == 4, "with no room it did not stay on the ground");
            // A grave: what there is room for, the rest stays in it; and set down again.
            s->world.drops().clear();
            const uint32_t g = s->world.drops().add_grave("somebody", {{"wood", 12, 0.0f}, {"stone_axe", 1, 0.5f}}, at, s->clock.seconds());
            Request q = asking(Ask::TakeGrave, g);
            q.stacks = {{wood, 5, 0.0f}, {axe, 1, 0.5f}};
            const Answer some = act(q), more = act(q);
            const std::vector<engine::player::Carried> left = s->world.drops().grave_contents(g);
            want(some.ok && some.gives.size() == 2 && !more.ok && left.size() == 1 && left[0].count == 7, "the grave did not give five of its twelve and the axe");
            q = asking(Ask::SetDown);
            q.stacks = {{axe, 1, 0.5f}};
            for (int k = 0; k < 3; ++k) q.point[k] = at[k];
            const Answer down = act(q);
            int axes = 0;
            for (const Drops::Drop& d : s->world.drops().drops()) axes += d.item == "stone_axe" && d.wear == 0.5f ? d.count : 0;
            want(down.ok && axes == 1, "a worn axe was not set down as worn");
        }
        // Thrown down for somebody else; and into a chest and out of it, and built with.
        {
            s->world.drops().clear();
            Request q = asking(Ask::Toss);
            q.stacks = {{axe, 1, 0.5f}};
            for (int k = 0; k < 3; ++k) q.point[k] = me().feet[k] + (k == 1 ? 1.1f : 0.0f);
            q.vel[2] = 2.5f;
            const Answer down = act(q);
            const Drops::Drop* d = s->world.drops().find(uint32_t(down.target));
            want(down.ok && d && d->tossed && d->wear == 0.5f && lying("stone_axe") == 1, "the axe was not thrown down once");
            q.vel[2] = 15.0f;
            want(!act(q).ok && lying("stone_axe") == 1, "something was thrown down harder than anybody throws");
            const int chest_t = s->pieces.find("chest");
            const Answer bench = act(place(bench_t, 2.0f, 2.0f)), box = act(place(chest_t, -1.5f, 1.0f));
            q = asking(Ask::StorePut, box.target);
            q.slot = 2;
            q.stacks = {{wood, 30, 0.0f}};
            want(!act(q).ok, "something was put in a chest that was not open");
            Request lift = asking(Ask::Chest, box.target);
            lift.count = 1;
            want(act(lift).ok, "a chest was not opened");
            const Answer in = act(q);
            q = asking(Ask::StorePut, box.target);
            q.slot = 2;
            q.stacks = {{axe, 1, 0.5f}};
            const Answer swap = act(q);
            want(box.ok && in.ok && in.gives.empty() && swap.ok && swap.gives.size() == 1 && swap.gives[0].count == 30, "an axe put where the wood was did not change places with it");
            q = asking(Ask::StorePut, box.target);
            q.slot = -1;
            q.stacks = {{wood, 30, 0.0f}};
            act(q);
            q = asking(Ask::StoreTake, box.target);
            q.slot = 2;
            q.stacks = {{axe, 1, 0.5f}};
            const Answer out = act(q), twice = act(q);
            want(out.ok && out.gives.size() == 1 && out.gives[0].wear == 0.5f && !twice.ok, "the axe did not come out once");
            q = asking(Ask::StoreMove, box.target);
            q.slot = 0;
            q.into = 5;
            q.count = 10;
            act(q);
            const auto holds = [&] { int n = 0; for (const auto& c : by_id(box.target)->store) n += c.item == "wood" ? c.count : 0; return n; };
            want(by_id(box.target) && by_id(box.target)->store.size() == 10 && by_id(box.target)->store[5].count == 10 && holds() == 30, "ten of thirty were not moved over within it");
            q = place(floor_t, 3.0f, 0.0f);
            q.stacks = {{wood, 4, 0.0f}};
            const Answer deck = act(q);
            want(deck.ok && holds() == 26, "a floor was not built with four wood out of the chest");
            q = asking(Ask::Draw);
            q.stacks = {{wood, 27, 0.0f}};
            const Answer much = act(q);
            q.stacks = {{wood, 20, 0.0f}, {wood, 6, 0.0f}};
            const Answer all = act(q);
            want(!much.ok && all.ok && holds() == 0, "more came out of the chest than was in it, or not all of it did");
            q = place(floor_t, -3.0f, -1.0f);
            q.stacks = {{wood, 4, 0.0f}};
            const size_t had = s->builds.pieces().size();
            want(!act(q).ok && s->builds.pieces().size() == had, "a floor went up with wood that is not there");
            for (uint64_t k : {deck.target, box.target, bench.target}) act(asking(Ask::TakeDown, k));
            s->world.drops().clear();
        }
        std::snprintf(line, sizeof line, "%s: struck, chopped, mined, dug, built, fed, cooked, picked up, each once (the slowest answer %.2f s)%s%s", L.how, double(slowest),
                      wrong.empty() ? "" : " -- ", wrong.c_str());
        check(bad == 0 && (L.ping == 0.0f) == (slowest == 0.0f), line);
    }
    const Link::Tally& T = s->link.tally;
    std::snprintf(line, sizeof line, "the line did lose some (%llu of %llu sent) and bring some twice (%llu); the host was asked again %llu times and out of turn %llu",
                  static_cast<unsigned long long>(T.lost), static_cast<unsigned long long>(T.sent), static_cast<unsigned long long>(T.twice),
                  static_cast<unsigned long long>(s->host.tally.again), static_cast<unsigned long long>(s->host.tally.early));
    check(T.lost > 10 && T.twice > 10 && s->host.tally.again > 5 && T.bad == 0, line);

    size_t twice = 0;
    for (const auto& h : heard) twice += h.second == 1 ? 0 : 1;
    std::snprintf(line, sizeof line, "%zu times something reached them, and they were told of it once each", heard.size());
    check(heard.size() == 9 && twice == 0, line);
    s->link.on_event = listens;

    // --- what is refused ---
    s->link.rough(0.0f, 0.0f);
    s->link.clear();
    go(home[0] + spot, home[1]);
    for (int i = 0; i < 30; ++i) s->step(kStep);
    {
        const uint32_t id = put("amalthea", 1.6f, 100.0f);
        Request q = strike(id, 10.0f);
        q.player = 1;
        q.id = 1;
        std::vector<Answer> out;
        s->host.receive(q, out);
        s->host.receive(q, out);
        const float after = S.creatures.find_live(id)->health;
        check(out.size() == 2 && out[0].ok && out[1].ok && out[1].through == out[0].through && after == 100.0f - 10.0f * out[0].through,
              "one sent twice is done once, and answered the same");
        // Out of turn: the third waits for the second.
        out.clear();
        Request c = q, b = q;
        b.id = 2;
        c.id = 3;
        s->host.receive(c, out);
        const bool held = out.empty() && S.creatures.find_live(id)->health == after;
        s->host.receive(b, out);
        check(held && out.size() == 2 && out[0].id == 2 && out[1].id == 3, "one that overtakes another waits for it");
        s->host.forget(1);

        auto refused = [&](const Request& r, Why why) {
            const float h = S.creatures.find_live(id)->health;
            const Answer a = act(r);
            return !a.ok && a.why == why && S.creatures.find_live(id)->health == h;
        };
        S.creatures.find_live(id)->health = 1000.0f;
        Request r = strike(id, 10.0f);
        r.target = id + 1000;
        check(refused(r, Why::NotThere), "a blow at a creature that is not there");
        r = strike(id, 10.0f);
        r.serial += 1;
        check(refused(r, Why::NotThere), "... or at one that has died and left its number to another");
        r = strike(id, 10.0f);
        r.player = 9;
        check(refused(r, Why::NoPlayer), "... or from nobody");
        r = strike(id, 10.0f);
        go(me().feet[0] - 12.0f, me().feet[2]);
        check(refused(r, Why::OutOfReach), "a hand twelve metres from the body it belongs to");
        r = strike(id, 10.0f);
        check(refused(r, Why::OutOfReach), "a blow at a creature thirteen metres off");
        for (int k = 0; k < 3; ++k) r.point[k] = r.from[k] + (k == 0 ? 1.5f : 0.0f);
        check(refused(r, Why::OutOfReach), "... and one that says it was struck where it is not");
        r = strike(id, std::nanf(""));
        // Refused before it is sent; and by the host, had it come some other way.
        const bool sent = !refused(r, Why::Malformed);
        r.id = 1;
        const Answer a = s->host.answer(r);
        check(!sent && a.why == Why::Malformed && S.creatures.find_live(id)->health == 1000.0f, "a blow of no number");
        S.creatures.remove(id);
    }
    {
        // The ground, too deep for the pick; with something that is no digging tool.
        Request q = asking(Ask::Dig);
        const float x = std::round(me().feet[0] * 2.0f) * 0.5f, z = std::round((me().feet[2] + 0.5f) * 2.0f) * 0.5f;
        const float top = s->world.ground_below(x, z, me().feet[1] + 2.0f);
        aim(q, x, top - 0.5f, z);
        q.radius = 0.5f;
        q.item = axe;
        const uint64_t serial = s->world.dig_serial();
        const Answer blunt = act(q);
        q.item = 65000;
        const Answer nothing = act(q);
        q.item = pick;
        aim(q, x + 8.0f, top, z);
        const Answer far_off = act(q);
        // A shaft to stand in, then the floor of it, past what horn reaches.
        s->world.dig(x, top - 3.0f, z, 2.5f, -4.0f, 1);
        Person& p = me();
        p.feet[1] = s->world.ground_below(x, z, top - 3.0f);
        q = asking(Ask::Dig);
        aim(q, x, std::floor(p.feet[1] * 2.0f) * 0.5f, z);
        q.radius = 0.5f;
        q.item = pick;
        const Answer deep = act(q);
        check(!blunt.ok && !nothing.ok && far_off.why == Why::OutOfReach && deep.why == Why::TooDeep && s->world.dig_serial() == serial + 1,
              "a dig with an axe, with nothing, out of reach, and deeper than the pick goes");
        go(home[0] + spot + 9.0f, home[1]);
    }
    {
        // Built things: in the air, of no kind, too far off; the world's own; a
        // thing out of reach.
        const Answer bench = act(place(bench_t, 2.0f, 2.0f));
        Request q = place(floor_t, 2.0f, 0.0f);
        q.point[1] += 2.5f;
        const Answer air = act(q);
        q = place(60000, 2.0f, 0.0f);
        const Answer kind = act(q);
        q = place(floor_t, 11.0f, 0.0f);
        const Answer far_off = act(q);
        s->builds.set_world_owned(uint32_t(bench.target));
        const Answer theirs = act(asking(Ask::TakeDown, bench.target));
        go(me().feet[0] + 20.0f, me().feet[2]);
        const Answer reach = act(asking(Ask::TakeDown, bench.target));
        const bool there = by_id(bench.target) != nullptr;
        go(me().feet[0] - 20.0f, me().feet[2]);
        check(bench.ok && air.why == Why::NoSupport && !kind.ok && far_off.why == Why::OutOfReach && theirs.why == Why::NotYours && reach.why == Why::OutOfReach && there,
              "a floor on air, a piece of no kind, one eleven metres off, and what is the world's or out of reach taken down");
        s->builds.remove(uint32_t(bench.target));
    }
    {
        // What lies about: from too far, and on its way to somebody else.
        s->world.drops().clear();
        Person two = me();
        two.id = 2;
        two.feet[0] += 3.0f;
        two.bag.clear();
        s->people.push_back(two);
        const float at[3] = {me().feet[0] + 1.5f, me().feet[1] + 1.0f, me().feet[2]}, away[3] = {at[0] + 30.0f, at[1], at[2]};
        const uint32_t near_it = s->world.drops().add("stone", 3, at, s->clock.seconds()), off = s->world.drops().add("wood", 3, away, s->clock.seconds());
        auto pick_up = [&](Person& p, uint32_t id) {
            Request q = s->asking(p, Ask::PickUp);
            q.player = p.id;
            q.target = id;
            for (int k = 0; k < 3; ++k) q.point[k] = p.feet[k];
            return q;
        };
        const Answer far_off = act(pick_up(s->people[0], off)), first = act(pick_up(s->people[0], near_it)), second = act(pick_up(s->people[1], near_it));
        Request grab = s->asking(s->people[1], Ask::Take);
        grab.player = 2;
        grab.target = near_it;
        grab.count = 3;
        const Answer stolen = act(grab);
        me().room = 100;
        me().bag.clear();
        for (int i = 0; i < 120; ++i) s->step(kStep);
        check(far_off.why == Why::OutOfReach && first.ok && !second.ok && stolen.why == Why::NotYours && me().bag[stone] == 3 && s->people[1].bag.empty(),
              "a pile thirty metres off; and what is on its way to one is not another's to take");
        // Nobody answers for what has reached them: it falls, and is not lost.
        s->world.drops().clear();
        const uint32_t left = s->world.drops().add("stone", 6, at, s->clock.seconds());
        const auto hears = s->link.on_event;
        s->link.on_event = nullptr;
        act(pick_up(s->people[0], left));
        for (int i = 0; i < 60 * 12; ++i) s->step(kStep);
        s->link.on_event = hears;
        check(s->world.drops().pulling() == 0 && lying("stone") == 6, "what reaches somebody who never says is on the ground again");
        s->people.pop_back();
    }
    {
        // More at once than anybody has any business asking.
        s->link.rough(0.15f, 0.0f);
        int no = 0, yes = 0;
        for (int i = 0; i < int(kAhead) + 6; ++i)
            s->link.ask(1, asking(Ask::PickPlant, 1), [&](const Answer& a) { ++(a.why == Why::TooMany ? no : yes); });
        const int at_once = no;
        s->link.settle();
        check(at_once == 6 && yes == int(kAhead) && s->link.waiting() == 0, "past 64 waiting the rest are turned away, and the 64 are answered");
        // The world is changed under what is still on its way.
        int told = 0;
        s->link.ask(1, asking(Ask::PickPlant, 1), [&](const Answer& a) { told += a.why == Why::Refused ? 1 : 0; });
        s->link.clear();
        const Answer after = act(asking(Ask::PickPlant, 1));
        check(told == 1 && after.why == Why::NotThere, "a line that is cleared tells whoever was waiting, and starts afresh");
        s->link.rough(0.0f, 0.0f);
    }
    check(act(asking(Ask::TakeRound, 12345)).why == Why::NotThere, "a round of firewood that is not there");
    {
        Request q = asking(Ask::Judge, 12345);
        q.serial = 9;
        q.by = 1;
        check(act(q).why == Why::NotThere, "a blow nobody struck is not theirs to judge");
        q.by = 4;
        check(act(q).why == Why::Malformed, "nor is there a fifth thing it can have met");
    }
    {
        Request q = asking(Ask::Look);
        q.person = one_look();
        q.person.hand = -1;
        for (int& w : q.person.wears) w = -1;
        check(act(q).ok && s->looks.all[1].is == q.person, "what somebody looks like is as they say");
    }
    {
        // Dying, waking and throwing, as somebody at another machine says them.
        s->world.drops().clear();
        float woke[3] = {0, 0, 0};
        int times = 0;
        const auto was = s->host.woke;
        s->host.woke = [&](int, const float at[3]) { ++times; for (int k = 0; k < 3; ++k) woke[k] = at[k]; };
        for (int k = 0; k < 3; ++k) s->host.start[k] = me().feet[k];
        Request q = asking(Ask::Wake);
        for (int k = 0; k < 3; ++k) q.point[k] = me().feet[k] + (k == 0 ? 2.0f : 0.0f);
        const Answer start = act(q);
        q.point[0] += 40.0f;
        const Answer anywhere = act(q);
        const int bed_t = s->pieces.find("wood_bed") >= 0 ? s->pieces.find("wood_bed") : [&] { for (int i = 0; i < s->pieces.size(); ++i) if (s->pieces[i].bed) return i; return -1; }();
        const float flat[4] = {0, 0, 0, 1}, there[3] = {me().feet[0] + 60.0f, me().feet[1], me().feet[2]};
        const uint32_t bed = s->builds.place(bed_t, there, flat, 0.0, true), wall = s->builds.place(floor_t, there, flat, 0.0, true);
        for (int k = 0; k < 3; ++k) q.point[k] = there[k] + (k == 0 ? 1.1f : 0.0f);
        q.target = bed;
        const Answer in_bed = act(q);
        q.target = wall;
        const Answer on_wall = act(q);
        q.target = 999999;
        const Answer nowhere = act(q);
        check(start.ok && !anywhere.ok && in_bed.ok && !on_wall.ok && !nowhere.ok && times == 2 && std::fabs(woke[0] - q.point[0]) < 1e-3f,
              "somebody wakes where the world starts, or by a bed that stands, and nowhere else");
        s->host.woke = was;
        s->host.can_sleep = [](uint32_t) { return true; };
        s->host.pinged = [](int, const float*) {};
        q.ask = Ask::Sleep;
        q.target = 0;
        for (int k = 0; k < 3; ++k) q.point[k] = me().feet[k];
        const Answer up = act(q);
        const Answer look_here = act(asking(Ask::Ping));
        check(up.ok && look_here.ok, "getting up and pointing are always done");
        // A raft where they stand, for want of water: every way there is to have to do with her.
        const uint32_t her = s->vessels.add(s->pieces.find("raft"), me().feet, 0.0f);
        Request h = asking(Ask::Helm);
        h.target = her;
        h.count = 1;
        const Answer taken = act(h);
        Request ram = asking(Ask::Ram);
        ram.target = her;
        for (int k = 0; k < 3; ++k) ram.point[k] = me().feet[k];
        ram.damage = 3.0f;
        const Answer struck = act(ram), again = act(ram);
        h.count = 0;
        for (int k = 0; k < 3; ++k) h.point[k] = me().feet[k];
        h.vel[0] = h.vel[1] = h.vel[2] = 0.0f;
        const Answer given = act(h), twice = act(h);
        Request lean = asking(Ask::Shove);
        lean.target = her;
        lean.dir[0] = 1.0f; lean.dir[1] = lean.dir[2] = 0.0f;
        lean.damage = 500.0f;
        const Answer leant = act(lean);
        Request haul = asking(Ask::Haul);
        haul.target = her;
        const Answer hauled = act(haul), gone = act(haul);
        check(taken.ok && struck.ok && struck.left < struck.whole && !again.ok && given.ok && !twice.ok && leant.ok && hauled.ok && !hauled.gives.empty() && !gone.ok,
              "a raft is steered, run ashore once, given back once, leant on and hauled out once");
        // Nothing is lying about here to have hold of: that is `logs`' to test.
        const Answer no_log = act(asking(Ask::Hold, 5)), no_lean = act(asking(Ask::Lean, 5));
        check(!no_log.ok && !no_lean.ok, "nobody has hold of a log there is not, nor leans on it");
        s->builds.remove(bed);
        s->builds.remove(wall);
        Request g = asking(Ask::Grave);
        for (int k = 0; k < 3; ++k) g.point[k] = me().feet[k];
        g.stacks = {{stone, 7, 0.0f}, {axe, 1, 0.25f}};
        const Answer grave = act(g);
        const std::vector<engine::player::Carried> in = s->world.drops().grave_contents(uint32_t(grave.target));
        g.stacks = {{60000, 1, 0.0f}};
        const Answer nothing = act(g);
        check(grave.ok && in.size() == 2 && in[0].count == 7 && in[1].wear == 0.25f && !nothing.ok, "what they had on them is in a grave where they fell, and nothing of no table");
        const int spear = s->items.find("spear");
        s->world.drops().set_held_stays("spear", 0.0f);       // it can be held
        Request t = asking(Ask::Throw);
        t.item = spear;
        t.wear = 0.5f;
        for (int k = 0; k < 3; ++k) t.point[k] = t.from[k];
        t.vel[1] = 8.0f;
        t.vel[2] = 12.0f;
        const Answer thrown = act(t);
        const Drops::Drop* fly = s->world.drops().find(uint32_t(thrown.target));
        const bool flies = fly && fly->flying && fly->wear == 0.5f && fly->thrower == 1;
        t.vel[2] = 190.0f;
        const Answer shot = act(t);
        t.vel[2] = 12.0f;
        t.item = stone;
        const Answer no_throw = act(t);
        t.item = spear;
        t.point[0] += 30.0f;
        const Answer from_far = act(t);
        check(thrown.ok && flies && !shot.ok && (!no_throw.ok || s->items[stone].thrown.has) && !from_far.ok, "a spear thrown flies, worn as it was; not faster than an arm can, nor from elsewhere");
        s->world.drops().clear();
    }
    {
        int not_ready = 0;
        for (Ask a : {Ask::Know, Ask::Talk, Ask::Heard, Ask::Visited, Ask::Site, Ask::Got}) {
            Request q = asking(a, 1);
            q.serial = 1;
            q.item = 1;
            q.count = 1;
            q.name = "hermit_copper";
            not_ready += act(q).why == Why::NotReady ? 1 : 0;
        }
        check(not_ready == 6, "a world with no story in it answers nothing of one");
    }
    s->host.answered = nullptr;
    int all = 0;
    std::string lost;
    for (const auto& g : given) all += g.second;
    for (const auto& c : short_of) lost += " " + std::to_string(int(c.first));
    std::snprintf(line, sizeof line, "all %d answers of %zu kinds come out of their bytes with nothing left behind%s%s", all, given.size(),
                  lost.empty() ? "" : ": not kind", lost.c_str());
    check(short_of.empty() && given.size() == size_t(Ask::kCount), line);
}

// TWO ENDS OF A REAL LINE (transport.h, party.h), both in this program, over this machine's
// own address: who is let in and who is not and why, a world told of over it, and leaving.
void sockets_test(const std::function<void(bool, const char*)>& check) {
    using namespace engine::server;
    char line[600];
    std::string err;
    const std::string where = "127.0.0.1:" + std::to_string(kPort + 11);

    // --- the words said before the game ---
    const Terms ours = terms_here(uint32_t(worldgen::kGeneratorVersion), "");
    {
        std::vector<Word> all(4);
        all[0].hello.terms = ours;
        all[0].hello.name = "Ariadne";
        all[1].is = Word::Is::Welcome;
        all[1].welcome.player = 3;
        all[1].welcome.seed = 0x1122334455667788ull;
        all[1].welcome.field = 77;
        all[1].welcome.world = "crete";
        all[1].welcome.host = "Minos";
        all[2].is = Word::Is::No;
        all[2].no = "the world is full";
        all[3].is = Word::Is::Begin;
        all[3].begin.at[2] = -412.5f;
        size_t same = 0, cut = 0, cuts = 0, in = 0, wrong = 0;
        std::vector<std::vector<uint8_t> > wire;
        for (const Word& w : all) {
            std::vector<uint8_t> b, c;
            Word back;
            write(w, b);
            const bool ok = read(b.data(), b.size(), back);
            write(back, c);
            same += ok && b == c ? 1 : 0;
            for (size_t n = 0; n < b.size(); ++n, ++cuts) cut += read(b.data(), n, back) ? 0 : 1;
            b.push_back(0);
            cut += read(b.data(), b.size(), back) ? 0 : 1;
            ++cuts;
            b.pop_back();
            wire.push_back(b);
        }
        uint64_t x = 88172645463325252ull;
        auto next = [&] { x ^= x << 13; x ^= x >> 7; x ^= x << 17; return x; };
        for (int i = 0; i < 300000; ++i) {
            std::vector<uint8_t> b = wire[size_t(next() % wire.size())];
            if (i & 1) for (int k = int(next() % 5) + 1; k > 0; --k) b[size_t(next() % b.size())] = uint8_t(next());
            else { const size_t head = 6; b.resize(head + size_t(next() % 200)); for (size_t k = head; k < b.size(); ++k) b[k] = uint8_t(next()); }
            Word w;
            if (!read(b.data(), b.size(), w)) continue;
            ++in;
            for (float v : w.begin.at) wrong += std::fabs(v) <= kFarthest ? 0 : 1;
            wrong += w.hello.name.size() <= kMaxName && w.hello.terms.tables.size() <= 64 && w.no.size() <= 300 ? 0 : 1;
        }
        std::snprintf(line, sizeof line, "what is said before the game reads back (%zu of 4), cut short is refused (%zu of %zu), and of 300000 of rubbish %zu are words and none out of range", same, cut, cuts, in);
        check(same == 4 && cut == cuts && in > 0 && wrong == 0, line);
        Terms other = ours;
        ++other.protocol;
        const std::string a = unlike(ours, other);
        other = ours;
        ++other.generator;
        const std::string g = unlike(ours, other);
        size_t named = 0;
        for (size_t i = 0; i < ours.tables.size(); ++i) {
            other = ours;
            ++other.tables[i].second;
            named += unlike(ours, other).find(ours.tables[i].first) != std::string::npos ? 1 : 0;
        }
        check(unlike(ours, ours).empty() && a.find("protocol") != std::string::npos && g.find("generator") != std::string::npos && named == ours.tables.size() && ours.tables[0].second != 0,
              "another protocol, another generator, or any one table that differs is said by its name");
    }

    // --- a host, and those who call ---
    std::unique_ptr<Server> s(new Server);
    if (!s->open(0, err)) { check(false, err.c_str()); return; }
    s->clock.set(12.0 * 3600.0);
    s->world.set_game_time(s->clock.seconds());
    s->sim.table.spawns.clear();
    s->settle();
    Party party;
    Welcome world;
    world.seed = 0;
    world.world = "crete";
    world.host = "Minos";
    int gone = 0, lost = 0, away = 0;
    party.came = [&](int id, const std::string& name, const float at[3]) {
        Person p;
        p.id = id;
        p.elsewhere = true;
        p.look.name = name;
        for (int k = 0; k < 3; ++k) p.feet[k] = at[k];
        s->people.push_back(p);
        s->feed.join(id);
        s->feed.let_jump(id, at);
    };
    party.went = [&](int id, const std::string&, bool was_lost) {
        ++gone;
        lost += was_lost ? 1 : 0;
        s->feed.leave(id);
        s->link.forget(id);
        s->people.erase(std::remove_if(s->people.begin(), s->people.end(), [&](const Person& p) { return p.id == id; }), s->people.end());
    };
    party.turned_away = [&](const std::string&, const std::string&) { ++away; };
    if (!party.open(where, s->link, ours, world, err)) { check(false, err.c_str()); return; }
    {
        Party second;
        std::string why;
        const bool refused = !second.open(where, s->link, ours, world, why);
        check(refused && !why.empty(), ("a port that is taken is said to be: " + why).c_str());
        Transport t;
        check(!t.call("nonsense", why) && !t.call("", why) && !t.call("1.2.3.4:99999", why), "what is no address is not called");
    }
    // One at another machine: a link of its own, and nobody's host.
    struct Joiner {
        Link link;
        engine::server::Guest guest;
        std::unique_ptr<Friend> f;
    };
    auto pump = [&](std::vector<Joiner*> all, float seconds, const std::function<bool()>& until) {
        const Clock::time_point t0 = Clock::now();
        while (ms_since(t0) < 1000.0 * double(seconds)) {
            party.update(float(kStep));
            s->step(kStep);
            for (Joiner* j : all) {
                j->guest.update(float(kStep));
                j->link.update(float(kStep));
                if (j->f) j->f->mirror.update(float(kStep));
            }
            if (until && until()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        return !until;
    };
    auto calls = [&](Joiner& j, const Terms& t, const char* name) {
        std::string e;
        if (!j.guest.call(where, t, name, e)) return e;
        pump({&j}, 12.0f, [&] { return j.guest.is() == engine::server::Guest::Is::Welcome || j.guest.is() == engine::server::Guest::Is::Over; });
        return j.guest.is() == engine::server::Guest::Is::Over ? j.guest.why() : std::string();
    };
    // In, with a world of their own that is fed by the line alone.
    auto comes_in = [&](Joiner& j) {
        const int id = j.guest.welcome().player;
        j.f.reset(new Friend);
        std::string e;
        if (!j.f->open(*s, id, e)) return false;
        Friend* f = j.f.get();
        Link* l = &j.link;
        f->mirror.voice.say = [l, id](const Places& p) { l->cast(id, true, p); };
        f->mirror.voice.tell = [l, id](const PersonState& p, double when) {
            Request q;
            q.ask = Ask::Look;
            q.person = p;
            q.when = when;
            return l->ask(id, q, nullptr);
        };
        f->mirror.amiss = [l, id](What w, const std::vector<uint64_t>& keys) { l->amiss(id, w, keys); };
        l->on_event = [f](int, const Event& ev) { f->mirror.hear(ev); };
        l->on_places = [f](int, bool up, const Places& p) { if (!up) f->mirror.hear(p); };
        j.guest.begin(j.link, s->people[0].feet);
        return true;
    };
    {
        Joiner a, b, c;
        Terms t = ours;
        ++t.protocol;
        const std::string proto = calls(a, t, "one");
        t = ours;
        ++t.generator;
        const std::string gen = calls(b, t, "two");
        t = ours;
        t.tables[1].second ^= 1;
        const std::string table = calls(c, t, "three");
        check(proto.find("protocol") != std::string::npos && gen.find("generator") != std::string::npos && table.find("pieces.json") != std::string::npos && away == 3 && party.here() == 0,
              ("turned away over the line, each told why: \"" + proto + "\"; \"" + gen + "\"; \"" + table + "\"").c_str());
    }
    {
        // A stranger who sends rubbish, one who says nothing, and nobody at home.
        Transport t;
        std::string why;
        bool closed = false, open = false;
        t.opened = [&](uint32_t p) { open = true; const uint8_t junk[9] = {1, 2, 3, 4, 5, 6, 7, 8, 9}; t.send(p, junk, 9, true); const uint8_t more[5] = {0, 9, 9, 9, 9}; t.send(p, more, 5, true); };
        t.closed = [&](uint32_t, const std::string& w, bool) { closed = true; why = w; };
        std::string e;
        t.call(where, e);
        pump({}, 10.0f, [&] { t.poll(); return closed; });
        check(open && closed && party.coming() == 0, ("rubbish is hung up on: " + why).c_str());
        Joiner j;
        j.guest.call("127.0.0.1:" + std::to_string(kPort + 12), ours, "x", e);
        pump({&j}, 12.0f, [&] { return j.guest.is() == engine::server::Guest::Is::Over; });
        check(j.guest.is() == engine::server::Guest::Is::Over, ("where nobody listens it is said: " + j.guest.why()).c_str());
    }
    const float home[3] = {s->people[0].feet[0], s->people[0].feet[1], s->people[0].feet[2]};
    for (const float ping : {0.0f, 0.15f}) {
        Transport::rough(0.5f * ping, ping > 0.0f ? 0.01f : 0.0f);      // both ends are this program
        Joiner j;
        const std::string no = calls(j, ours, "Ariadne");
        const bool named = j.guest.welcome().world == "crete" && j.guest.welcome().host == "Minos" && j.guest.welcome().player == 2;
        if (!no.empty() || !comes_in(j)) { check(false, ("Ariadne is let in: " + no).c_str()); break; }
        const Clock::time_point t0 = Clock::now();
        const bool ready = pump({&j}, 15.0f, [&] { return j.f->mirror.whole(); });
        const double took = ms_since(t0) * 0.001;
        // They dig, build and walk, and the host does the same beside them.
        const int id = j.guest.welcome().player, floor_t = s->pieces.find("workbench");      // which needs no other
        int done = 0, asked = 0;
        const uint64_t sent = s->link.tally.down;
        float x = 0.0f;
        const Clock::time_point t1 = Clock::now();
        for (int i = 0; i < 8; ++i) {
            Place at;
            at.of = Place::Of::Person;
            at.key = uint64_t(id);
            x += 1.5f;
            at.pos[0] = home[0] + x * 0.4f;
            at.pos[2] = home[2] + 2.0f;
            at.pos[1] = s->world.ground_below(at.pos[0], at.pos[2], home[1] + 6.0f);
            at.speed = 2.0f;
            j.f->mirror.me(at);
            PersonState look;
            look.name = "Ariadne";
            look.there = true;
            look.lit = (i & 1) != 0;
            j.f->mirror.voice.look(look);
            Person here;
            for (int k = 0; k < 3; ++k) here.feet[k] = at.pos[k];
            Request q = s->asking(here, i & 1 ? Ask::Dig : Ask::Place);
            q.player = id;
            q.point[0] = at.pos[0] + 1.0f;
            q.point[2] = at.pos[2] + 1.5f;
            q.point[1] = s->world.ground_below(q.point[0], q.point[2], home[1] + 6.0f);
            for (int k = 0; k < 3; ++k) q.hit[k] = q.point[k];
            q.dir[1] = -1.0f; q.dir[2] = 0.0f;
            q.radius = 0.5f;
            q.item = s->items.find("copper_pick");
            q.type = floor_t;
            ++asked;
            j.link.ask(id, q, [&](const Answer& a) { done += a.ok ? 1 : 0; });
            pump({&j}, 0.4f, nullptr);
        }
        pump({&j}, 8.0f, [&] { return j.link.waiting() == 0; });
        const double kbs = double(s->link.tally.down - sent) / 1024.0 / (ms_since(t1) * 0.001);
        s->feed.marks_every = 0.05f;
        size_t n = 1;
        std::string how;
        pump({&j}, 8.0f, [&] { how = apart(*s, *j.f, s->people[0], n); return n == 0 && s->feed.owed(id) == 0; });
        s->feed.marks_every = 1.0f;
        Place last;
        double when = 0.0;
        const bool walked = s->feed.bodies.at(id, last, when) && std::fabs(last.pos[0] - (home[0] + x * 0.4f)) < 0.05f && s->looks.all.count(id) && s->looks.all[id].is.lit;
        std::snprintf(line, sizeof line, "at %.0f ms%s somebody comes in over the line and has the whole world in %.1f s; %d of %d things asked are done, %.1f KB/s, a ping measured of %.0f ms; %zu differences%s%s",
                      double(ping) * 1000.0, ping > 0.0f ? " and 2% loss" : "", took, done, asked, kbs, double(party.quality(id).ping_s) * 1000.0, n, n ? ": " : "", how.c_str());
        check(named && ready && done == asked && n == 0 && walked && kbs < 32.0, line);
        const int before = gone;
        j.guest.leave();
        pump({&j}, 5.0f, [&] { return gone > before; });
        check(gone == before + 1 && lost == 0 && party.here() == 0 && s->people.size() == 1 && !s->looks.all.count(id), "they leave, and nothing of them is left");
    }
    {
        // Four of them where there is room for three; and the host closes.
        Transport::rough(0.0f, 0.0f);
        Joiner j[4];
        std::string said[4];
        for (int i = 0; i < 4; ++i) said[i] = calls(j[i], ours, "x");
        check(said[0].empty() && said[1].empty() && said[2].empty() && said[3].find("full") != std::string::npos && j[2].guest.welcome().player == 4, "a fourth is told that the world is full");
        comes_in(j[0]);
        pump({&j[0]}, 5.0f, [&] { return party.here() == 1; });
        j[1].guest.leave();
        party.close();
        pump({&j[0], &j[2]}, 5.0f, [&] { return j[0].guest.is() == engine::server::Guest::Is::Over && j[2].guest.is() == engine::server::Guest::Is::Over; });
        check(j[0].guest.is() == engine::server::Guest::Is::Over && j[0].guest.why().find("host") != std::string::npos && s->people.size() == 1,
              ("the host closes the world, and they are told: " + j[0].guest.why()).c_str());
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

#include "tools/server/story_test.inl"

// WHAT GROWS, FOR SOMEBODY FAR OFF: plants go round everybody (GameWorld::keep_round), so
// one is there to be picked, and a sapling to be struck, where the first of them has none.
void plants_test(const std::function<void(bool, const char*)>& check) {
    using namespace engine::server;
    std::string err;
    char line[200];
    std::unique_ptr<Server> s(new Server);
    if (!s->open(0, err)) { check(false, err.c_str()); return; }
    s->sim.table.spawns.clear();
    s->settle();
    engine::Forage& F = s->world.forage();
    const engine::SeedGround& G = s->world.ground();
    const float home[2] = {s->at[0], s->at[1]};
    // Dry ground there is something of each to do on, of the seed's own making.
    float there[2] = {0.0f, 0.0f};
    bool found = false;
    for (int i = 0; i < 64 && !found; ++i) {
        const float a = 0.0982f * float(i), x = home[0] + std::cos(a) * 450.0f, z = home[1] + std::sin(a) * 450.0f;
        bool kinds[2] = {false, false};
        for (int k = 0; G.height(x, z) > 3.0f && k < F.species_count(); ++k) {
            const float c = G.table().forage.species[size_t(k)].cell;
            std::vector<worldgen::ForageInstance> got;
            worldgen::forage_in_cells(G.world(), G.params(), G.table(), k, int((x - 60.0f) / c), int((z - 60.0f) / c), int((x + 60.0f) / c), int((z + 60.0f) / c), got);
            if (!got.empty()) kinds[F.struck_kind(k) ? 1 : 0] = true;
        }
        found = kinds[0] && kinds[1];
        there[0] = x; there[1] = z;
    }
    check(found, "somewhere 450 m from the start with things to pick and saplings");
    if (!found) return;
    Person p = s->people[0];
    p.id = 2;
    s->people.push_back(p);
    auto far_one = [&]() -> Person& { return *s->person(2); };
    s->stand(far_one(), there[0], there[1]);
    Friend f;
    if (!f.open(*s, 2, err)) { check(false, err.c_str()); return; }
    s->link.on_event = [&](int, const Event& e) { f.mirror.hear(e); };
    s->feed.join(2);
    auto run = [&](float secs, const std::function<bool()>& till) {
        for (float t = 0.0f; t < secs && !(till && till()); t += float(kStep)) {
            s->step(kStep);
            f.mirror.update(float(kStep));
            std::this_thread::sleep_for(std::chrono::microseconds(200));   // the plants' own thread is not the step's
        }
    };
    auto near_to = [&](float x, float z) {
        size_t n = 0;
        for (const worldgen::ForageInstance& k : F.plants()) n += std::hypot(k.x - x, k.z - z) < 100.0f ? 1 : 0;
        return n;
    };
    run(20.0f, [&] { return F.settled() && near_to(there[0], there[1]) > 0; });
    std::snprintf(line, sizeof line, "%zu plants round the one, %zu round the other, 450 m off", near_to(home[0], home[1]), near_to(there[0], there[1]));
    check(near_to(home[0], home[1]) > 0 && near_to(there[0], there[1]) > 0, line);
    for (const bool struck : {false, true}) {
        // Asked for by what the SEED says is there, as a friend's own machine has it, whether
        // or not the host does.
        worldgen::ForageInstance plant = {};
        float best = 1.0e9f;
        for (int k = 0; k < F.species_count(); ++k) {
            if (F.struck_kind(k) != struck) continue;
            const float c = G.table().forage.species[size_t(k)].cell;
            std::vector<worldgen::ForageInstance> got;
            worldgen::forage_in_cells(G.world(), G.params(), G.table(), k, int((there[0] - 60.0f) / c), int((there[1] - 60.0f) / c), int((there[0] + 60.0f) / c), int((there[1] + 60.0f) / c), got);
            for (const worldgen::ForageInstance& g : got) {
                const float d = std::hypot(g.x - there[0], g.z - there[1]);
                if (d < best) { best = d; plant = g; }
            }
        }
        s->stand(far_one(), plant.x + 1.2f, plant.z);
        Request q = s->asking(far_one(), struck ? Ask::StrikeSapling : Ask::PickPlant);
        q.target = plant.id;
        if (struck) {
            const float at[3] = {plant.x, plant.y + 0.8f, plant.z};
            float l = 0.0f;
            for (int k = 0; k < 3; ++k) { q.point[k] = at[k]; q.dir[k] = at[k] - q.from[k]; l += q.dir[k] * q.dir[k]; }
            for (float& d : q.dir) d /= std::sqrt(l);
        }
        Answer got;
        bool heard = false;
        s->link.ask(2, q, [&](const Answer& a) { got = a; heard = true; s->pocket(2, a); });
        run(10.0f, [&] { return heard; });
        engine::Forage::Done d;
        const bool done = F.done(plant.id, d);
        std::snprintf(line, sizeof line, "%s there is %s%s%s", struck ? "a sapling" : F.species(plant.species).name.c_str(), struck ? "struck" : "picked",
                      got.ok ? "" : ": refused, ", got.ok ? "" : why_text(got.why));
        check(got.ok && done && (struck ? d.blows == 1 && !s->world.drops().drops().empty() : d.picked && !far_one().bag.empty()), line);
    }
    run(3.0f, nullptr);
    size_t apart_by = 0;
    const std::string how = apart(*s, f, far_one(), apart_by);
    check(apart_by == 0, ("their copy of the world has it so too" + (how.empty() ? how : ": " + how)).c_str());
    // The one goes for a walk: what the other wants stays, and what neither does is let go.
    s->stand(s->people[0], home[0] - 200.0f, home[1]);
    run(20.0f, [&] { return F.settled() && s->t > 0.0; });
    const size_t kept = near_to(there[0], there[1]);
    s->people.pop_back();
    run(1.0f, nullptr);
    std::snprintf(line, sizeof line, "%zu are kept while the first walks about, and %zu when the second has gone", kept, near_to(there[0], there[1]));
    check(kept > 0 && near_to(there[0], there[1]) == 0, line);
}

// Somebody joins the world that is open.
// VESSELS (docs/adr-036 phase 5): launched, steered and given back by somebody at another
// machine, with somebody else on her deck, through memory, over a bad line and over a worse.
void vessels_test(const std::function<void(bool, const char*)>& check) {
    using namespace engine::server;
    using engine::build::Raft;
    using engine::build::Rafts;
    char line[600];
    std::string err;
    std::unique_ptr<Server> s(new Server);
    if (!s->open(0, err)) { check(false, err.c_str()); return; }
    s->clock.set(12.0 * 3600.0);
    s->world.set_game_time(s->clock.seconds());
    s->world.set_rain(0.0f);
    s->sim.table.spawns.clear();
    // Open water, and as near as there is any.
    const float sea = s->world.ground().params().sea_level;
    float home[2] = {0, 0};
    bool found = false;
    for (float r = 60.0f; r < 6000.0f && !found; r += 40.0f)
        for (int i = 0; i < 24 && !found; ++i) {
            const float a = 0.2618f * float(i), x = s->at[0] + r * std::cos(a), z = s->at[1] + r * std::sin(a);
            bool open = true;
            for (float q = 0.0f; q <= 160.0f && open; q += 20.0f)
                for (int k = 0; k < 12 && open; ++k) open = s->world.ground().height(x + q * std::cos(0.5236f * float(k)), z + q * std::sin(0.5236f * float(k))) < sea - 3.0f;
            if (open) { home[0] = x; home[1] = z; found = true; }
        }
    check(found, "there is open water");
    const int raft = s->pieces.find("raft"), holkas = s->pieces.find("holkas"), bench = s->pieces.find("workbench");
    check(raft >= 0 && holkas >= 0 && bench >= 0, "there is a raft, a ship and a bench");
    if (!found || raft < 0 || holkas < 0 || bench < 0) return;
    s->people[0].feet[0] = home[0]; s->people[0].feet[1] = sea; s->people[0].feet[2] = home[1];
    for (int id = 2; id <= 3; ++id) {
        Person p;
        p.id = id;
        p.elsewhere = true;
        for (int k = 0; k < 3; ++k) p.feet[k] = s->people[0].feet[k];
        s->people.push_back(p);
    }
    const float none[4] = {0, 0, 0, 1}, by[3] = {home[0], sea - 1.0f, home[1]};
    s->builds.place(bench, by, none, 0.0, true);
    s->settle();
    for (Person& p : s->people) { p.feet[0] = home[0]; p.feet[1] = sea; p.feet[2] = home[1]; }

    std::map<int, std::unique_ptr<Friend> > friends;
    std::map<int, std::unique_ptr<Picture> > pics;
    const auto arrives = s->link.on_event;
    s->link.on_event = [&](int id, const Event& e) { if (e.tell == Tell::Arrived || !friends.count(id)) arrives(id, e); else friends[id]->mirror.hear(e); };
    const auto up = s->link.on_places;
    s->link.on_places = [&](int id, bool theirs, const Places& p) { if (theirs) up(id, theirs, p); else if (friends.count(id)) friends[id]->mirror.hear(p); };
    auto comes = [&](int id) {
        friends[id].reset(new Friend);
        pics[id].reset(new Picture);
        if (!friends[id]->open(*s, id, err)) { check(false, err.c_str()); return; }
        pics[id]->init(friends[id]->stores, friends[id]->mirror);
        s->feed.join(id);
    };
    comes(2);
    comes(3);
    // Each of them on his own machine: where he is, and what he has of the vessels.
    std::map<int, Person> own;
    for (const Person& p : s->people) { own[p.id] = p; own[p.id].look.there = true; own[p.id].look.name = "One"; }
    People host;
    std::function<void()> each;
    float went = 0.0f;                       // seconds run
    int frozen = 0;                          // steps the host's game stands still for
    auto run = [&](float secs) {
        for (float t = 0.0f; t < secs; t += float(kStep)) {
            went += float(kStep);
            for (auto& f : friends) {
                Friend& F = *f.second;
                Person& p = own[f.first];
                if (const Raft* r = F.vessels.find(p.on)) F.vessels.to_world(*r, p.on_at, p.feet);
                F.mirror.voice.me(Server::body(p));
                F.mirror.voice.look(p.look);
                Place hers;
                if (Helm::place(F.vessels, hers)) F.mirror.voice.vessel(hers); else F.mirror.voice.no_vessel();
            }
            if (frozen > 0) --frozen; else s->step(kStep);
            for (auto& f : friends) {
                Friend& F = *f.second;
                F.mirror.update(float(kStep));
                pics[f.first]->update(float(kStep), float(s->t));
                F.helm.follow(F.vessels, f.first, [&F](uint32_t id, Tracks::Seen& at) { return F.mirror.tracks.drawn(Place::Of::Vessel, id, at); }, float(kStep));
                if (F.helm.lost(F.vessels, f.first)) { F.vessels.leave(); own[f.first].on = 0; }
                F.vessels.step(float(kStep));
                F.vessels.rams().clear();
                pics[f.first]->people.decks([&F](uint32_t id, const float m[3], float w[3], float& yaw) { return F.vessels.deck(id, m, w, &yaw); }, float(kStep));
            }
            host.begin();
            for (int id = 2; id <= 3; ++id) {
                Tracks::Seen at;
                PersonState is;
                if (s->feed.bodies.drawn(id, at, is)) host.see(id, at.p, at.at, at.cut, is, s->items, float(kStep));
            }
            host.end();
            host.decks([&](uint32_t id, const float m[3], float w[3], float& yaw) { return s->vessels.deck(id, m, w, &yaw); }, float(kStep));
            if (each) each();
        }
    };
    // Asked by one of them, and waited for.
    struct Got { bool any = false; Answer a; };
    auto asked = [&](int id, Request q) {
        auto g = std::make_shared<Got>();
        for (int k = 0; k < 3; ++k) q.from[k] = own[id].feet[k];
        s->link.ask(id, q, [g](const Answer& a) { g->any = true; g->a = a; });
        return g;
    };
    auto wait = [&](const std::shared_ptr<Got>& g) { for (int i = 0; i < 200 && !g->any; ++i) run(0.05f); return g->a; };
    auto make = [&](Ask a, uint64_t target) { Request q; q.ask = a; q.target = target; return q; };
    auto launch = [&](int type, float dx, float dz) {
        Request q = make(Ask::Place, 0);
        q.type = type;
        q.point[0] = home[0] + dx; q.point[1] = sea; q.point[2] = home[1] + dz;
        q.turn[0] = 0.0f; q.turn[1] = 1.0f;
        return q;
    };
    auto helm = [&](uint32_t id) { Request q = make(Ask::Helm, id); q.count = 1; return q; };
    auto give = [&](int who) {
        Friend& F = *friends[who];
        const Raft* r = F.vessels.find(F.vessels.aboard());
        Request q;
        if (!r) return;
        const uint32_t id = r->id;
        Helm::word(*r, q);
        F.helm.left(id);
        for (int k = 0; k < 3; ++k) q.from[k] = own[who].feet[k];
        s->link.ask(who, q, [&F, id](const Answer&) { F.helm.heard(id, F.mirror.tracks.now()); });
        F.vessels.leave();
    };
    auto stands = [&](int who, uint32_t id, float x, float y, float z) { Person& p = own[who]; p.on = id; p.on_at[0] = x; p.on_at[1] = y; p.on_at[2] = z; p.on_yaw = 0.7f; };
    auto swims = [&](int who) { Person& p = own[who]; p.on = 0; p.yaw = 0.0f; };
    // All three worlds against each other, when all has come to rest and been told.
    auto same = [&](std::string& how) {
        size_t n = 0;
        const float at[2] = {home[0], home[1]};
        for (auto& f : friends) {
            std::vector<std::string> d;
            n += differences(s->stores(), f.second->stores, at, 400.0f, 3, d);
            for (const std::string& w : d) how += " " + std::to_string(f.first) + ": " + w + ";";
        }
        return n;
    };

    const struct { const char* name; float ping, loss, late; } lines[] = {
        {"through memory", 0.0f, 0.0f, 0.35f}, {"at 150 ms and 2% loss", 0.15f, 0.02f, 0.75f}, {"at 150 ms and 20% loss", 0.15f, 0.20f, 1.3f}};
    for (const auto& L : lines) {
        std::printf("  vessels %s\n", L.name);
        s->link.rough(L.ping, L.loss);
        for (int id = 2; id <= 3; ++id) {
            swims(id);
            for (int k = 0; k < 3; ++k) own[id].feet[k] = k == 0 ? home[0] : k == 1 ? sea : home[1];
            s->feed.let_jump(id);
        }
        run(2.0f);

        // LAUNCHED: once however often it is sent, where there is water and a bench, and not
        // on top of another.
        Request far_off = launch(raft, 60.0f, 0.0f);
        const Why no_reach = wait(asked(2, far_off)).why;
        const Answer up_there = wait(asked(2, launch(holkas, 8.0f, 0.0f)));
        const Why on_top = wait(asked(3, launch(raft, 8.0f, 1.0f))).why;
        const uint32_t ship = uint32_t(up_there.target);
        run(1.5f + L.late);
        size_t have = s->vessels.list().size();
        for (auto& f : friends) have += f.second->vessels.list().size();
        std::snprintf(line, sizeof line, "a guest launches a ship: %s, and there is one here and one with each of them (%zu); 60 m off is %s, on top of her %s", up_there.ok ? "she floats" : why_text(up_there.why), have,
                      why_text(no_reach), why_text(on_top));
        bool fell = true;
        for (const Rafts* v : {&s->vessels, &friends[2]->vessels, &friends[3]->vessels}) {
            const Raft* r = v->find(ship);
            fell = fell && r && !r->dropping && r->launched < 100.0f;
        }
        check(!up_there.ok || fell, "and she fell in from above for each of them");
        check(up_there.ok && have == 3 && no_reach == Why::OutOfReach && on_top == Why::Taken, line);
        if (!up_there.ok) return;

        // ONE TILLER. Both ask at once.
        const auto a2 = asked(2, helm(ship)), a3 = asked(3, helm(ship));
        wait(a2);
        wait(a3);
        const int pilot = a2->a.ok ? 2 : 3, mate = 5 - pilot;
        std::snprintf(line, sizeof line, "two take the tiller at once: one has it, the other is told %s", why_text((a2->a.ok ? a3 : a2)->a.why));
        check(a2->a.ok != a3->a.ok && (a2->a.ok ? a3 : a2)->a.why == Why::Taken && s->vessels.find(ship)->helm == pilot, line);
        Friend &P = *friends[pilot], &M = *friends[mate];
        P.vessels.board(ship);
        const engine::build::VesselDef& V = P.vessels.def(*P.vessels.find(ship)).vessel;
        stands(pilot, ship, V.seat[0], V.seat[1], V.seat[2]);
        const float spot[3] = {0.4f, 0.9f, 2.0f};
        stands(mate, ship, spot[0], spot[1], spot[2]);
        run(1.0f + L.late);

        // SHE SAILS, turning, with the mate on her deck. Wherever anybody has her, there she was.
        std::vector<std::array<float, 4> > trail;
        struct Eye { float off = 0.0f, late = 0.0f, step = 0.0f, deck = 0.0f; size_t looks = 0, blind = 0; float was[2] = {0, 0}; bool any = false; } eyes[2];
        P.vessels.find(ship)->ladder = 4;
        const float from[2] = {P.vessels.find(ship)->pos[0], P.vessels.find(ship)->pos[2]};
        float fastest = 0.0f;
        const float t0 = went;
        each = [&] {
            const Raft& r = *P.vessels.find(ship);
            P.vessels.steer(went - t0 > 6.0f ? 0.6f : 0.0f);
            trail.push_back({{went, r.pos[0], r.pos[2], r.yaw}});
            fastest = (std::max)(fastest, std::hypot(r.vel[0], r.vel[1]));
            if (went - t0 < 1.0f + L.late) return;
            const Rafts* of[2] = {&s->vessels, &M.vessels};
            const People* folk[2] = {&host, &pics[mate]->people};
            for (int e = 0; e < 2; ++e) {
                Eye& E = eyes[e];
                const Raft* v = of[e]->find(ship);
                if (!v) { ++E.blind; continue; }
                float best = 1.0e9f, then = 0.0f;
                for (size_t i = 0; i + 1 < trail.size(); ++i) {
                    // Off the way between two steps of hers.
                    const float dx = trail[i + 1][1] - trail[i][1], dz = trail[i + 1][2] - trail[i][2], l2 = dx * dx + dz * dz;
                    const float u = l2 > 0.0f ? (std::max)(0.0f, (std::min)(1.0f, ((v->pos[0] - trail[i][1]) * dx + (v->pos[2] - trail[i][2]) * dz) / l2)) : 0.0f;
                    const float d = std::hypot(v->pos[0] - trail[i][1] - u * dx, v->pos[2] - trail[i][2] - u * dz);
                    if (d < best) { best = d; then = trail[i][0]; }
                }
                E.off = (std::max)(E.off, best);
                E.late = (std::max)(E.late, went - then);
                if (E.any) E.step = (std::max)(E.step, std::hypot(v->pos[0] - E.was[0], v->pos[2] - E.was[1]) / float(kStep));
                E.was[0] = v->pos[0]; E.was[1] = v->pos[2];
                E.any = true;
                ++E.looks;
                // Whoever is on her is on the same plank of her, in everybody's eyes.
                int seen = 0;
                for (const engine::server::Person& p : folk[e]->all()) {
                    if (p.id != pilot && !(e == 0 && p.id == mate)) continue;
                    float m[3];
                    of[e]->to_local(*v, p.at, m);
                    const float* want = p.id == pilot ? V.seat : spot;
                    E.deck = (std::max)(E.deck, std::sqrt((m[0] - want[0]) * (m[0] - want[0]) + (m[1] - want[1]) * (m[1] - want[1]) + (m[2] - want[2]) * (m[2] - want[2])));
                    ++seen;
                }
                E.blind += seen == (e == 0 ? 2 : 1) ? 0 : 1;
            }
        };
        run(14.0f);
        // A SATYR IN THE WATER hits her meanwhile, which is the host's to say.
        s->vessels.damage(ship, 25.0f);
        run(1.0f + L.late);
        const float health = s->vessels.find(ship)->health;
        const float sailed = std::hypot(P.vessels.find(ship)->pos[0] - from[0], P.vessels.find(ship)->pos[2] - from[1]);
        for (int e = 0; e < 2; ++e) {
            const Eye& E = eyes[e];
            std::snprintf(line, sizeof line, "she sails %.0f m at up to %.1f m/s; %s has her within %.3f m of where she was, %.2f s after at most, never faster than %.1f m/s, and those aboard within %.3f m of their place on her (%zu looks, %zu blind)",
                          double(sailed), double(fastest), e == 0 ? "the host" : "the one aboard", double(E.off), double(E.late), double(E.step), double(E.deck), E.looks, E.blind);
            check(sailed > 25.0f && fastest > 4.0f && E.looks > 500 && E.blind == 0 && E.off < (L.loss > 0.1f ? 0.25f : 0.06f) && E.late < L.late && E.step < 1.6f * fastest && E.deck < 0.02f, line);
        }
        check(P.vessels.find(ship)->health == health && M.vessels.find(ship)->health == health && health < V.mass_kg, "what a creature does to her everybody has");
        check(P.vessels.aboard() == ship, "and she is the same one's to steer throughout");
        // Where the mate is, the host has him: there his blows are struck from.
        {
            const Person& p = *s->person(mate);
            const Raft& r = *s->vessels.find(ship);
            float w[3];
            s->vessels.to_world(r, spot, w);
            const float d = std::hypot(p.feet[0] - w[0], p.feet[2] - w[2]);
            std::snprintf(line, sizeof line, "the host has him %.2f m from there", double(d));
            check(p.on == ship && d < 0.3f, line);
        }
        // Not to be shoved, nor hauled out, nor steered by anybody else.
        Request push = make(Ask::Shove, ship);
        push.dir[0] = 1.0f; push.dir[2] = 0.0f;
        push.damage = 1.0e4f;
        const Why shoved = wait(asked(mate, push)).why, hauled = wait(asked(mate, make(Ask::Haul, ship))).why, rammed = wait(asked(mate, make(Ask::Ram, ship))).why;
        check(shoved == Why::Taken && hauled == Why::Taken && rammed == Why::NotYours, "steered, she is not to be shoved or hauled out, nor run ashore by another");
        // What somebody who does not steer her says of her is nothing; nor what is absurd.
        {
            const uint64_t was = s->feed.bodies.tally.absurd;
            const Raft r = *s->vessels.find(ship);
            Places lie;
            lie.when = 1.0e6;
            lie.tick = 1;
            Place p = Helm::there(r);
            p.pos[0] += 0.5f;
            lie.all.assign(1, p);
            s->feed.bodies.take(mate, lie, s->feed.time());
            Place q;
            q.of = Place::Of::Person;
            q.key = uint64_t(mate);
            q.on = 4711;
            lie.all.assign(1, q);
            s->feed.bodies.take(mate, lie, s->feed.time());
            q.on = ship;
            q.pos[0] = 300.0f;
            lie.all.assign(1, q);
            s->feed.bodies.take(mate, lie, s->feed.time());
            check(s->feed.bodies.tally.absurd == was + 3, "a vessel that is not theirs, a deck that is none and a place far off it are not believed");
        }
        // SHE STRIKES LAND, once: at no more than she can do.
        {
            Request ram = make(Ask::Ram, ship);
            const Raft& r = *P.vessels.find(ship);
            for (int k = 0; k < 3; ++k) ram.point[k] = r.pos[k];
            ram.damage = V.ram_safe_ms + 0.5f;
            const Answer hit = wait(asked(pilot, ram));
            const float want = health - 0.5f * V.ram_damage;
            std::snprintf(line, sizeof line, "she strikes land half a metre a second too fast: %.1f health to %.1f", double(health), double(hit.left));
            check(hit.ok && std::fabs(hit.left - want) < 0.01f && std::fabs(s->vessels.find(ship)->health - want) < 0.01f, line);
        }
        // GIVEN BACK, under way: she glides on from there and lies still, the same for all.
        // Well after the last word there was of her, which had her where she struck.
        run(4.0f);
        each = nullptr;
        // THE HOST'S GAME STANDS STILL for a fifth of a second, as it goes and again as the
        // tiller is given back: she does not stop dead under whoever is aboard.
        float start = 0.0f, pace[2] = {-1.0f, -1.0f}, at_[2][2] = {{0, 0}, {0, 0}};
        bool seen_ = false;
        auto starts = [&](bool both) {
            const Raft* of[2] = {M.vessels.find(ship), P.vessels.find(ship)};
            for (int e = 0; e < (both ? 2 : 1); ++e) {
                const float v = std::hypot(of[e]->pos[0] - at_[e][0], of[e]->pos[2] - at_[e][1]) / float(kStep);
                if (seen_ && pace[e] >= 0.0f) start = (std::max)(start, std::fabs(v - pace[e]));
                pace[e] = seen_ ? v : -1.0f;
                at_[e][0] = of[e]->pos[0]; at_[e][1] = of[e]->pos[2];
            }
            seen_ = true;
        };
        each = [&] { starts(false); };
        frozen = 12;
        run(3.0f);
        each = nullptr;
        const float stood = start;
        start = 0.0f;
        seen_ = false;
        pace[0] = pace[1] = -1.0f;
        const Raft last = *P.vessels.find(ship);
        give(pilot);
        swims(pilot);
        own[pilot].feet[0] += 3.0f;
        float jerk = 0.0f, was[2][2] = {{0, 0}, {0, 0}};
        bool any = false;
        each = [&] {
            starts(true);
            const Raft* of[2] = {P.vessels.find(ship), M.vessels.find(ship)};
            for (int e = 0; e < 2; ++e) {
                if (any) jerk = (std::max)(jerk, std::hypot(of[e]->pos[0] - was[e][0], of[e]->pos[2] - was[e][1]) / float(kStep));
                was[e][0] = of[e]->pos[0]; was[e][1] = of[e]->pos[2];
            }
            any = true;
        };
        run(0.1f + L.ping);
        frozen = 12;
        run(25.0f);
        each = nullptr;
        {
            const float v0 = std::hypot(last.vel[0], last.vel[1]);
            std::snprintf(line, sizeof line, "the host's game stands for 0.2 s: at %.1f m/s her speed changes by %.2f m/s at most from one frame to the next as she sails, and by %.2f as she is given back", double(v0), double(stood), double(start));
            check(stood < 0.25f * v0 && start < 0.25f * v0, line);
        }
        {
            const Raft& r = *s->vessels.find(ship);
            const float on = std::hypot(r.pos[0] - last.pos[0], r.pos[2] - last.pos[2]), v0 = std::hypot(last.vel[0], last.vel[1]);
            std::string how;
            const size_t n = same(how);
            std::snprintf(line, sizeof line, "given back at %.1f m/s she glides %.1f m and lies still, nobody seeing her go faster than %.1f m/s; %zu differences%s", double(v0), double(on), double(jerk), n, how.c_str());
            check(r.helm == 0 && !r.moving && on < v0 * V.moored_tau_s + 1.0f && jerk < 1.3f * v0 + 0.5f && n == 0, line);
        }
        // SHOVED by the one in the water.
        {
            swims(mate);
            const Raft r = *s->vessels.find(ship);
            for (int id = 2; id <= 3; ++id) { own[id].feet[0] = r.pos[0] - 0.5f * s->pieces[holkas].w - 0.3f; own[id].feet[1] = sea - 0.8f; own[id].feet[2] = r.pos[2]; s->feed.let_jump(id); }
            run(1.0f + L.late);
            Answer got;
            for (int i = 0; i < 20; ++i) { asked(mate, push); run(0.1f); }
            run(0.5f + L.late);
            const Raft& now = *s->vessels.find(ship);
            const float moved = std::hypot(now.pos[0] - r.pos[0], now.pos[2] - r.pos[2]);
            own[mate].feet[0] -= 20.0f;
            s->feed.let_jump(mate);
            run(1.0f + L.late);
            const Why far_away = wait(asked(mate, push)).why;
            std::snprintf(line, sizeof line, "leant on for two seconds she goes %.2f m, no harder than anybody can push; from 20 m off it is %s", double(moved), why_text(far_away));
            check(moved > 0.05f && moved < 4.0f && far_away == Why::OutOfReach, line);
        }
        // WHO STEERS IS GONE, with no word: she lies where he was last seen to have her.
        {
            const Raft r = *s->vessels.find(ship);
            own[pilot].feet[0] = r.pos[0]; own[pilot].feet[2] = r.pos[2];
            s->feed.let_jump(pilot);
            run(0.5f + L.late);
            const Answer again = wait(asked(pilot, helm(ship)));
            P.vessels.board(ship);
            stands(pilot, ship, V.seat[0], V.seat[1], V.seat[2]);
            P.vessels.find(ship)->ladder = 1;            // by the oars, whatever way she lies
            run(6.0f);
            const Raft& seen = *s->vessels.find(ship);
            const float x = seen.pos[0], z = seen.pos[2];
            s->host.forget(pilot);
            s->feed.leave(pilot);
            s->link.forget(pilot);
            const int whose = seen.helm;
            friends.erase(pilot);
            pics.erase(pilot);
            run(20.0f);
            const Raft* r2 = s->vessels.find(ship);
            const float on = r2 ? std::hypot(r2->pos[0] - x, r2->pos[2] - z) : 1.0e9f;
            std::string how;
            const size_t n = same(how);
            std::snprintf(line, sizeof line, "the one at the tiller drops out: nobody has it (%d), she goes %.1f m on and lies there, %zu vessels in all, %zu differences%s", whose, double(on), s->vessels.list().size(), n, how.c_str());
            check(again.ok && whose == 0 && s->vessels.list().size() == 1 && on > 2.0f && on < 40.0f && n == 0, line);
            // AND COMES AGAIN, as anybody does who joins late.
            swims(pilot);
            own[pilot].feet[0] = x; own[pilot].feet[1] = sea; own[pilot].feet[2] = z;
            comes(pilot);
            run(4.0f + 2.0f * L.late);
            how.clear();
            const size_t m = same(how);
            std::snprintf(line, sizeof line, "and coming again finds her there: %zu differences%s", m, how.c_str());
            check(m == 0 && friends[pilot]->vessels.find(ship) != nullptr && friends[pilot]->vessels.find(ship)->launched > 100.0f, line);   // ... and does not see her launched
        }
        Friend& P2 = *friends[pilot];
        // SHE SINKS under him, by the host's word.
        {
            const Raft r = *s->vessels.find(ship);
            for (int id = 2; id <= 3; ++id) { own[id].feet[0] = r.pos[0] - 3.0f; own[id].feet[2] = r.pos[2]; s->feed.let_jump(id); }
            run(0.5f + L.late);
            const Answer third = wait(asked(pilot, helm(ship)));
            P2.vessels.board(ship);
            stands(pilot, ship, V.seat[0], V.seat[1], V.seat[2]);
            run(2.0f);
            s->vessels.damage(ship, 1.0e6f);
            run(1.0f + L.late);
            const bool thrown = P2.vessels.aboard() == 0 && own[pilot].on == 0, sinks = M.vessels.find(ship) && M.vessels.find(ship)->sinking;
            run(V.sink_s + 1.0f + L.late);
            size_t left = s->vessels.list().size();
            for (auto& f : friends) left += f.second->vessels.list().size();
            std::snprintf(line, sizeof line, "sunk by the host she is taken from under him%s, seen to go down%s, and is gone from everywhere (%zu left)", thrown ? "" : " NOT", sinks ? "" : " NOT", left);
            check(third.ok && thrown && sinks && left == 0, line);
        }
        // TAKEN BACK, not from under anybody, once, for what she cost.
        {
            for (int id = 2; id <= 3; ++id) { swims(id); own[id].feet[0] = home[0]; own[id].feet[1] = sea; own[id].feet[2] = home[1]; s->feed.let_jump(id); }
            run(1.0f + L.late);
            const Answer r = wait(asked(2, launch(raft, 5.0f, 0.0f)));
            run(1.0f + L.late);
            stands(3, uint32_t(r.target), 0.0f, 0.3f, 0.0f);
            run(1.0f + L.late);
            const Why under = wait(asked(2, make(Ask::Haul, r.target))).why;
            swims(3);
            own[3].feet[0] = home[0];
            run(1.0f + L.late);
            const auto one = asked(2, make(Ask::Haul, r.target)), two = asked(3, make(Ask::Haul, r.target));
            wait(one);
            wait(two);
            int wood = 0;
            for (const auto& g : {one, two}) for (const Stack& k : g->a.gives) wood += k.item == s->items.find("wood") ? k.count : 0;
            run(1.0f + L.late);
            size_t left = s->vessels.list().size();
            for (auto& f : friends) left += f.second->vessels.list().size();
            std::snprintf(line, sizeof line, "a raft is not taken from under a friend (%s); two take her at once and one has her, for %d wood; %zu left", why_text(under), wood, left);
            check(r.ok && under == Why::Taken && one->a.ok != two->a.ok && wood == 50 && left == 0, line);
        }
    }
    s->link.rough(0.0f, 0.0f);
    for (auto& f : friends) if (f.second->mirror.tally.refused) check(false, "they had to refuse something they were told");
}

#include "logs_test.inl"
#include "chests_test.inl"

int join_it(Server& s) {
    std::string err;
    Person p = s.people[0];
    p.id = 2;
    s.people.push_back(p);
    Friend f;
    if (!f.open(s, 2, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    s.link.on_event = [&](int, const Event& e) { f.mirror.hear(e); };
    s.link.rough(0.15f, 0.02f);
    s.feed.join(2);
    double begin = -1.0;
    const double t0 = s.t;
    while (!f.mirror.whole() && s.t - t0 < 600.0) {
        s.step(kStep);
        f.mirror.update(float(kStep));
        if (begin < 0.0 && f.mirror.ready()) begin = s.t - t0;
    }
    const double took = s.t - t0, kb = double(s.link.tally.down) / 1024.0;
    size_t n = 0;
    s.feed.marks_every = 0.05f;
    for (int i = 0; i < 60 * 20; ++i) { s.step(kStep); f.mirror.update(float(kStep)); }
    const std::string how = apart(s, f, s.people[0], n);
    s.feed.marks_every = 1.0f;
    // What telling them costs each time it is done, twenty a second.
    std::vector<double> ms;
    for (int i = 0; i < 600; ++i) {
        const Clock::time_point a = Clock::now();
        s.feed.update(engine::server::Feed::kEvery, s.clock.rate(), true);
        ms.push_back(ms_since(a));
    }
    std::sort(ms.begin(), ms.end());
    std::printf("telling them takes %.3f ms in the median, %.3f at worst, twenty times a second\n", ms[ms.size() / 2], ms.back());
    std::printf("somebody joined at 150 ms and 2%% loss: ready in %.2f s, everything in %.2f s, %.1f KB (%llu bricks, %llu things); it differs in %zu things%s%s\n",
                begin, took, kb, static_cast<unsigned long long>(f.mirror.tally.bricks), static_cast<unsigned long long>(f.mirror.tally.things), n, n ? ": " : "", how.c_str());
    return n ? 1 : 0;
}

#include "dedicated_test.inl"
#include "same_test.inl"
#include "onlook_test.inl"

// The parts, one list: what runs them, and what --list-tests says of them (engine/test_list.h has
// the game's; tools/tests/run.py reads both).
const struct Part { const char* name; void (*run)(const std::function<void(bool, const char*)>&); } kParts[] = {
    {"world", world_test}, {"plants", plants_test}, {"creatures", creatures_test}, {"felling", felling_test}, {"hits", hits_test}, {"messages", messages_test},
    {"vessels", vessels_test}, {"chests", chests_test}, {"logs", logs_test}, {"sockets", sockets_test}, {"changes", changes_test}, {"moving", moving_test}, {"picture", picture_test}, {"people", people_test},
    {"judged", judged_test}, {"company", company_test}, {"story", story_test}, {"bandwidth", bandwidth_test}, {"dedicated", dedicated_test}, {"same", same_test}, {"onlook", onlook_test}};

int list_tests() {
    for (const Part& p : kParts)
        std::printf("{\"name\": \"%s\", \"args\": \"--self-test %s\", \"report\": \"\", \"said\": \"\", \"after\": \"\", "
                    "\"kind\": \"check\", \"sections\": \"\", \"needs\": \"nothing\", \"clock\": \"wall\"}\n", p.name, p.name);
    return 0;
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
    bool any = false;
    for (const Part& p : kParts) {
        if (!only.empty() && only != p.name) continue;
        any = true;
        p.run(check);
    }
    if (!any) { std::printf("  FAIL  no part called %s\n", only.c_str()); return 1; }
    std::printf("%d failures\n", fails);
    return fails;
}

}  // namespace

int serve(int argc, char** argv);        // serve.cpp

int main(int argc, char** argv) {
    // The server itself, and what is said to one that runs.
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "--home" || std::string(argv[i]) == "--tell" || std::string(argv[i]) == "--crowd") return serve(argc, argv);
    std::string dir;
    double seconds = 0.0;
    bool join = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--list-tests") return list_tests();
        if (a == "--self-test") return self_test(i + 1 < argc ? argv[i + 1] : "");
        if (a == "--seconds" && i + 1 < argc) seconds = std::atof(argv[++i]);
        else if (a == "--join") join = true;
        else if (a[0] != '-' && dir.empty()) dir = a;
        else { std::fprintf(stderr, "what is %s?\n", a.c_str()); return 2; }
    }
    if (dir.empty()) {
        std::fprintf(stderr, "server --home <folder> [--set key=value]    the server: docs/server.md\nserver --tell <folder> \"<order>\"\nserver <world folder> [--seconds <n>] [--join]\nserver --self-test [part]\n");
        return 2;
    }
    return run(dir, seconds, join);
}
