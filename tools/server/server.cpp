// ---------------------------------------------------------------------------
// THE SERVER, as far as it goes (docs/adr-036-multiplayer.md phase 3, step 1):
// a program with no window and no graphics that opens a world's save and keeps
// it running -- the ground and what was dug from it, the trees and rocks, the
// plants, what lies on the ground, the clock and the weather. It is the game's
// own GameWorld, and it is what will become the dedicated server.
//
//   server <world folder> [--seconds <n>]   open it and run (until Ctrl-C)
//   server --self-test                      a world made, saved, opened and
//                                           compared; exit code = failures
//
// It NEVER WRITES a save it opened. There are no players, creatures or
// buildings in it yet, and nothing in it collides: it names the files of the
// save it does not read. Run it from the repository root, as the engine is.
// ---------------------------------------------------------------------------
#include "engine/player/items.h"
#include "engine/progress/world_clock.h"
#include "engine/rocks/mining.h"
#include "engine/save/saves.h"
#include "engine/trees/felled_save.h"
#include "engine/world/game_world.h"
#include "worldgen/generator_version.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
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

// Round the players, once there are any. A server needs what can be touched,
// not what can be seen, so this is far under the renderer's draw distances.
const float kReach = 192.0f;
const double kStep = 1.0 / 60.0;

struct Server {
    GameWorld world;
    engine::progress::WorldClock clock;
    engine::player::ItemTable items;
    engine::Mining mining;
    size_t felled = 0;
    double t = 0.0;                      // seconds of play since it started
    float at[2] = {0.0f, 0.0f};          // where the world is kept awake: the start

    bool open(uint64_t seed, std::string& err) {
        if (!items.load("game/data/items.json", err)) return false;
        if (!world.open(seed, err)) return false;
        clock.set_day_length(items.day_length_s);
        world.drops().set_tuning(items.drops);
        for (int i = 0; i < items.size(); ++i)
            world.drops().set_shape(items[i].id, engine::Drops::Shape(items[i].drop_shape));
        world.drops().set_ground([this](float x, float z, float y) { return world.ground_below(x, z, y); });
        const worldgen::SpawnPoint& s = world.ground().world().spawn;
        at[0] = s.x;
        at[1] = s.z;
        return true;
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
        std::vector<uint32_t> down;
        if (!read(dir + "/trees.bin", err, [&](std::string& e) {
                return engine::read_felled((dir + "/trees.bin").c_str(), fid, down, e);
            })) return false;
        for (uint32_t id : down) world.tree_field().set_felled(id, true);
        felled = down.size();
        if (!read(dir + "/forage.bin", err, [&](std::string& e) {
                return world.forage().load((dir + "/forage.bin").c_str(), fid, e);
            })) return false;
        if (!read(dir + "/drops.bin", err, [&](std::string& e) {
                return world.drops().load((dir + "/drops.bin").c_str(), fid, e, mis);
            })) return false;
        if (!read(dir + "/mined.bin", err, [&](std::string& e) {
                return mining.load((dir + "/mined.bin").c_str(), fid, e, mis);
            })) return false;
        for (const auto& kv : mining.all()) world.rock_field().set_mined(kv.first, kv.second.left);
        world.rock_field().commit_drops();
        return true;
    }

    // Everything round the start, waited for.
    void settle() {
        world.stream_rocks(at[0], at[1], kReach, true);
        world.stream_trees(at[0], at[1], kReach, false);
        world.stream_trees(at[0], at[1], kReach, true);
        world.stream_forage(at[0], at[1], true);
        world.settle_on_ground(float(t), true);
    }

    void step(double dt) {
        t += dt;
        clock.run(float(dt));
        world.set_game_time(clock.seconds());
        world.update_weather(t);
        world.finish_async_dig();
        world.stream_rocks(at[0], at[1], kReach, false);
        world.stream_trees(at[0], at[1], kReach, false);
        world.stream_forage(at[0], at[1], false);
        world.settle_on_ground(float(t), false);
        world.drops().update(float(dt), clock.seconds());
    }

    void describe() {
        size_t lying = 0;
        for (const engine::Drops::Drop& d : world.drops().drops()) lying += d.gib ? 0 : 1;
        const engine::WeatherState& w = world.weather_state();
        std::printf("  day %d, %05.2f h; %s, wind %.1f m/s, rain %.2f\n", clock.day(), double(clock.hour()),
                    engine::Weather::sky_name(world.weather().sky_of(w.storm)), double(w.wind_speed),
                    double(world.rain_falling()));
        std::printf("  dug: %zu voxels in %zu bricks\n", world.edits().edited_voxels(), world.edits().brick_count());
        std::printf("  round the start (%.0f, %.0f): %zu trees standing (%zu felled in the world), %zu rocks "
                    "(%zu mined), %zu plants (%zu picked)\n",
                    double(at[0]), double(at[1]), world.tree_field().standing().size(), felled,
                    world.rock_field().rocks().size(), mining.all().size(), world.forage().plants().size(),
                    world.forage().picked_count());
        std::printf("  lying on the ground: %zu\n", lying);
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
    for (const char* f : {"structures.bin", "mobs.bin", "rafts.txt", "bushes.bin", "world_state.txt"})
        if (engine::saves::file_exists(dir + "/" + f)) std::printf(" %s", f);
    std::printf(" (and trees.bin's logs)\n");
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

int self_test() {
    int fails = 0;
    auto check = [&](bool ok, const char* what) {
        std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
        fails += ok ? 0 : 1;
    };
    const std::string dir = "build/server_test";
    std::string err;
    std::printf("server --self-test: seed 0, generator %d\n", worldgen::kGeneratorVersion);
    if (!engine::saves::make_dirs(dir)) { std::printf("  FAIL  cannot make %s\n", dir.c_str()); return 1; }

    std::unique_ptr<Server> a(new Server);
    if (!a->open(0, err)) { std::printf("  FAIL  open: %s\n", err.c_str()); return 1; }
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
    std::printf("%d failures\n", fails);
    return fails;
}

}  // namespace

int main(int argc, char** argv) {
    std::string dir;
    double seconds = 0.0;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--self-test") return self_test();
        if (a == "--seconds" && i + 1 < argc) seconds = std::atof(argv[++i]);
        else if (a[0] != '-' && dir.empty()) dir = a;
        else { std::fprintf(stderr, "what is %s?\n", a.c_str()); return 2; }
    }
    if (dir.empty()) {
        std::fprintf(stderr, "server <world folder> [--seconds <n>]\nserver --self-test\n");
        return 2;
    }
    return run(dir, seconds);
}
