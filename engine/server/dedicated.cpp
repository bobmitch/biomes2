#include "engine/server/dedicated.h"

#include "engine/mobs/minds.h"
#include "engine/player/survival.h"
#include "engine/save/saves.h"
#include "engine/server/night.h"
#include "engine/server/sha256.h"
#include "engine/world/background.h"
#include "engine/world/sun.h"
#include "worldgen/generator_version.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <random>
#include <system_error>
#include <thread>

#ifdef _WIN32
#include <share.h>
#include <stdio.h>
#else
#include <sys/file.h>
#endif

namespace engine {
namespace server {

using player::Player;
using Points = std::vector<std::array<float, 3> >;

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
std::string trimmed(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
bool read_lines(const std::string& path, std::vector<std::string>& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::string line;
    for (int c; (c = std::fgetc(f)) != EOF;) {
        if (c == '\n') { out.push_back(line); line.clear(); }
        else if (line.size() < 4096) line += char(c);
    }
    if (!line.empty()) out.push_back(line);
    std::fclose(f);
    return true;
}
// Whole or not at all, and for nobody else to read.
bool write_private(const std::string& path, const std::string& text) {
    const std::string tmp = path + ".new";
    std::error_code ec;
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    std::filesystem::permissions(tmp, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write, ec);
    const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    if (std::fclose(f) != 0 || !ok) return false;
    std::filesystem::rename(tmp, path, ec);
    return !ec;
}
bool number(const std::string& s, double& v) {
    char* end = nullptr;
    v = std::strtod(s.c_str(), &end);
    return !s.empty() && end && !*end && std::isfinite(v);
}
std::string some_password() {
    static const char kLetters[] = "abcdefghjkmnpqrstuvwxyz23456789";     // none that is taken for another
    std::random_device any;
    std::string s;
    for (int i = 0; i < 12; ++i) {
        if (i && i % 4 == 0) s += '-';
        s += kLetters[any() % (sizeof kLetters - 1)];
    }
    return s;
}

}  // namespace

// --- how it is to be ---------------------------------------------------------------------------

bool set_config(Config& c, const std::string& l, std::string& err) {
    const auto wrong = [&](const std::string& why) { err = why; return false; };
        const size_t eq = l.find('=');
        if (eq == std::string::npos) return wrong("'" + l + "' is not `key = value`");
        const std::string key = lower(trimmed(l.substr(0, eq))), v = trimmed(l.substr(eq + 1));
        double n = 0.0;
        const bool num = number(v, n), whole = num && n == std::floor(n);
        if (key == "name") { if (v.empty() || v.size() > kMaxName) return wrong("a name has 1 to " + std::to_string(kMaxName) + " letters"); c.name = v; }
        else if (key == "world") { if (v.empty() || saves::clean_name(v) != v) return wrong("'" + v + "' is no name for a world: letters, digits, spaces, - and _"); c.world = v; }
        else if (key == "seed") {
        // All sixty-four bits of it, which a number with a point has not room for.
        if (v.empty() || v.size() > 20 || v.find_first_not_of("0123456789") != std::string::npos) return wrong("a seed is a whole number");
        c.seed = std::strtoull(v.c_str(), nullptr, 10);
    }
        else if (key == "password") { if (v.size() > 64) return wrong("a password has at most 64 letters"); c.password = v; }
        else if (key == "port") { if (!whole || n < 1.0 || n > 65535.0) return wrong("a port is 1 to 65535"); c.port = int(n); }
        else if (key == "address") c.address = v;
        else if (key == "players") { if (!whole || n < 1.0 || n > kMostGuests) return wrong("players is 1 to " + std::to_string(kMostGuests)); c.players = int(n); }
        else if (key == "autosave") { if (!num || n < 0.5 || n > 60.0) return wrong("autosave is half a minute to 60"); c.autosave_min = float(n); }
        else return wrong("there is no setting '" + key + "'");
    return true;
}

bool load_config(Config& c, std::string& err, bool& made) {
    made = false;
    if (!saves::make_dirs(c.home)) { err = "cannot make the folder " + c.home; return false; }
    const std::string path = c.home + "/server.cfg";
    std::vector<std::string> lines;
    if (!read_lines(path, lines)) {
        if (saves::path_exists(path)) { err = path + " cannot be read"; return false; }
        if (c.password.empty()) c.password = some_password();
        if (!c.seed) c.seed = any_number() % 1000000000ull;
        char tail[256];
        std::snprintf(tail, sizeof tail, "port = %d\nplayers = %d\nautosave = %g\n", c.port, c.players, double(c.autosave_min));
        const std::string text = "# The server's own settings. Read as it starts: restart it after a change.\n"
                                 "# name       what those who join are told it is called\n"
                                 "# world      the folder of the world in worlds/\n"
                                 "# seed       which world a new one is; one that is there already keeps its own\n"
                                 "# password   what they must type to join; empty lets in anybody who knows the address\n"
                                 "# port       UDP. The firewall has to let it through\n"
                                 "# players    how many at once, " + std::to_string(kMostGuests) + " at most\n"
                                 "# autosave   minutes between saves while somebody is in\n"
                                 "name = " + c.name + "\nworld = " + c.world + "\nseed = " + std::to_string(c.seed) + "\npassword = " + c.password + "\n" + tail;
        if (!write_private(path, text)) { err = "cannot write " + path; return false; }
        made = true;
        return true;
    }
    for (size_t i = 0; i < lines.size(); ++i) {
        std::string l = trimmed(lines[i]);
        if (i == 0 && l.compare(0, 3, "\xEF\xBB\xBF") == 0) l = trimmed(l.substr(3));      // some editors put this first
        if (l.empty() || l[0] == '#') continue;
        std::string why;
        if (!set_config(c, l, why)) {
            err = path + ", line " + std::to_string(i + 1) + ": " + why;
            return false;
        }
    }
    return true;
}

// --- opening -------------------------------------------------------------------------------------

std::string Dedicated::dir() const { return saves::world_dir(config.world); }

void Dedicated::note(const std::string& line) { if (say) say(line); }

Files Dedicated::files() {
    Files f;
    f.world = &world;
    f.sim = &sim;
    f.builds = &builds;
    f.vessels = &vessels;
    f.mining = &mining;
    f.story = &story;
    f.state = &state;
    f.clock = &clock;
    // The bushes broken in a game somebody hosted are its picture's to know: kept as they are.
    f.save_more = [this](const std::string& to, std::string& err) {
        const std::string from = dir() + "/bushes.bin";
        if (!saves::file_exists(from)) return true;
        std::error_code ec;
        std::filesystem::copy_file(from, to + "/bushes.bin", std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) err = from + ": " + ec.message();
        return !ec;
    };
    return f;
}

bool Dedicated::tables(std::string& err) {
    if (!items.load("game/data/items.json", err) || !recipes.load("game/data/recipes.json", items, err) || !pieces.load("game/data/pieces.json", err)) return false;
    std::vector<std::string> sites;
    for (const worldgen::SiteKind& k : world.ground().table().sites.kinds) sites.push_back(k.name);
    if (!meanings_.load("game/data/sites.json", sites, &items, err)) return false;
    if (!(err = foods_unknown(pieces, items)).empty()) return false;
    return sun::load("worldgen/data/archetypes.json"), true;
}

bool Dedicated::open(const Config& c, std::string& err) {
    config = c;
    saves::set_root(c.home);
    saves::set_log_dir(c.home + "/logs");
    if (!saves::make_dirs(c.home + "/logs") || !saves::make_dirs(c.home + "/tell")) { err = "cannot write in " + c.home; return false; }
    // Whose world it is, before anything is built.
    saves::WorldMeta m;
    std::string merr;
    bool there = saves::read_world_meta(dir(), m, merr);
    if (!there && saves::path_exists(dir())) { err = dir() + " is there and is no world: " + merr; return false; }
    if (there && m.field_id != SeedGround::field_id_for(m.seed)) {
        err = dir() + " was made by generator " + std::to_string(m.generator) + " and this server is generator " + std::to_string(worldgen::kGeneratorVersion) + ", which cannot open it";
        return false;
    }
    const uint64_t seed = there ? m.seed : c.seed;
    SeedGround::world_seed = seed;
    std::vector<std::string> bans;
    read_lines(c.home + "/bans.txt", bans);
    for (const std::string& l : bans) {
        const std::string t = trimmed(l);
        const size_t sp = t.find(' ');
        if (!t.empty()) bans_[t.substr(0, sp)] = sp == std::string::npos ? "" : trimmed(t.substr(sp));
    }

    background::gives_way = true;
    const int cores = int((std::max)(1u, std::thread::hardware_concurrency())), hands = (std::max)(1, (std::min)(3, cores - 1));
    if (!world.open(seed, err, hands, 1)) return false;
    if (!tables(err) || !physics.init(err, 16384)) return false;
    joins();
    RockMeshes rocks;
    if (!sim.props.build(world.ground().table(), "worldgen/data/archetypes.json", &rocks, err)) return false;
    if (!sim.load_table(world, "game/data/creatures.json", err)) return false;
    if (!(err = drops_unknown(sim.table, items)).empty()) return false;
    if (!sim.init_nav(world, builds, hands, err) || !sim.init_minds(physics, err)) return false;
    sim.minds.light() = items.stealth.light;
    sim.minds.set_sea(world.ground().table().sea_level);
    ground.init(&world, &physics, &sim.props, rocks, hands);
    std::vector<std::string> kinds;
    for (const mobs::CreatureKind& k : sim.table.kinds) kinds.push_back(k.id);
    if (!words_.load("game/data/dialogue.json", &items, &kinds, err) || !prefabs_.load("game/data/prefabs.json", pieces, err)) return false;
    wires();

    if (there) {
        const Loaded l = load_files(files(), dir());
        // It would be saved over.
        if (!l.broken.empty() || l.mismatch) { err = "this world cannot be read whole, and nothing has been touched: " + (l.broken.empty() ? l.err : l.broken); return false; }
        vessels.let_go(0);
        for (int p = 1; p <= kMaxPlayer; ++p) vessels.let_go(p);        // whoever steered as it was saved is not here
    } else {
        clock.set(double(items.start_hour) * 3600.0);
        std::string e;
        bool mis = false;
        story.load("", world.ground().field_id(), any_number(), e, mis);
    }
    world.set_game_time(clock.seconds());
    start_weather();
    if (!there && !save()) { err = "the new world cannot be saved in " + dir(); return false; }

    Welcome w;
    w.seed = seed;
    w.field = world.ground().field_id();
    w.world = sendable(config.world);
    w.host = sendable(config.name);
    company.party.door.guests = config.players;
    company.party.door.password = config.password;
    company.party.door.shut = [this](const std::string& address) { return bans_.count(address) ? std::string("you are not let in here") : std::string(); };
    const Terms ours = terms_here(uint32_t(worldgen::kGeneratorVersion), "");
    if (!company.open(config.address.empty() ? std::to_string(config.port) : config.address + ":" + std::to_string(config.port), ours, w, err)) return false;
    open_ = true;
    note((there ? "opened " : "made ") + dir() + ": seed " + std::to_string(seed) + ", day " + std::to_string(clock.day()) + ", " + std::to_string(builds.pieces().size()) + " pieces built");
    note("listening on UDP port " + std::to_string(company.party.port()) + ", for " + std::to_string(config.players) + " players" + (config.password.empty() ? ", with NO PASSWORD: anybody can come in" : ", with a password"));
    return true;
}

// What each part of it asks of the others.
void Dedicated::joins() {
    const worldgen::SpawnPoint& s = world.ground().world().spawn;
    clock.set_day_length(items.day_length_s);
    Drops& D = world.drops();
    D.set_tuning(items.drops);
    for (int i = 0; i < items.size(); ++i) D.set_shape(items[i].id, Drops::Shape(items[i].drop_shape));
    D.set_ground([this](float x, float z, float y) { return world.ground_below(x, z, y); });
    D.set_physics(&physics);
    held_bodies(items, D);
    PhysicsWorld::Buoyancy b;
    b.water_kg_m3 = items.buoyancy.water_kg_m3;
    b.linear_drag = items.buoyancy.linear_drag;
    b.angular_drag = items.buoyancy.angular_drag;
    physics.set_buoyancy(b);
    physics.set_column_height([this](float x, float z) { return world.ground().height(x, z); });
    physics.set_dry_fn([this](float x, float y, float z) { const float p[3] = {x, y, z}; return vessels.in_hold(p); });
    builds.init(&pieces, &physics);
    vessels.init(&pieces);
    vessels.set_me(0, false);
    vessel_world(vessels, world, physics, nullptr);
    sim.init_bodies(world, physics);
    sim.felling.set_tuning(items.logs);
    sim.items = &items;
    sim.recipes = &recipes;
    sim.watched = true;                     // whoever sees a body is somewhere else
    sim.targets = [this] {
        std::vector<mobs::Combat::Target> t;
        for (const Player* p : players) {
            mobs::Combat::Target q;
            q.player = p->id;
            q.present = p->on_foot && !(host.night.passing() && host.night.lies(p->id));
            q.judges = q.present;
            for (int k = 0; k < 3; ++k) q.feet[k] = p->feet[k];
            t.push_back(q);
        }
        return t;
    };
    const auto of = [this](int id) { return company.of(id); };
    Simulation::Effects& e = sim.effects;
    e.caught = [this, of](const mobs::Mob& m, int c, int by) {
        if (Player* p = of(by)) p->said.push_back("The " + lower(sim.table.kinds[size_t(m.kind)].name) + (c == kBurning ? " catches fire" : " is bleeding"));
    };
    e.succumbed = [of](const std::string& name, int by) { if (Player* p = of(by)) p->said.push_back(name + " dies"); };
    e.dying = [this](const mobs::Mob& m, int killer) { if (script_ok) script.creature_killed(sim.table.kinds[size_t(m.kind)].id, m.pos, m.id, killer); };
    e.doused = [this](const build::Placed& q) {
        for (Player* p : players)
            if (std::hypot(q.pos[0] - p->feet[0], q.pos[2] - p->feet[2]) < 30.0f) p->said.push_back("The rain puts out the " + lower(pieces[int(q.type)].name));
    };
    // Somebody at a tiller is not reached over the hull (ADR-023 decision 12).
    sim.vessels = [this](const float from[3], const float way[3], float reach, float damage, float player_d, int player) {
        const build::Raft* r = vessels.steered_by(player);
        if (r && from[1] < r->pos[1] + 0.6f && vessels.hull_distance(*r, from) <= reach) { vessels.damage(r->id, damage); return true; }
        float t = 0.0f;
        const uint32_t id = vessels.ray(from, way, reach, t);
        if (!id || (player_d >= 0.0f && t >= player_d)) return false;
        vessels.damage(id, damage);
        return true;
    };
    world.on_edit([this](const float lo[3], const float hi[3]) {
        ground.invalidate(lo, hi);
        sim.nav.invalidate_box(lo, hi);
    });
    world.on_edits_loaded([this] { sim.nav.invalidate_all(); });
    thrown.items = &items;
    thrown.world = &world;
    thrown.physics = &physics;
    thrown.sim = &sim;
    const auto its = [of](const Drops::Drop& d, const std::string& line) { if (Player* p = of(d.thrower)) p->said.push_back(line); };
    thrown.broke = [this, its](const Drops::Drop& d, int it) { its(d, "Your " + lower(items[it].name) + " is broken"); };
    thrown.doused = [this, its](const Drops::Drop& d, int it) { its(d, "The water puts the " + lower(items[it].name) + " out"); };
    for (int k = 0; k < 3; ++k) host.start[k] = k == 0 ? s.x : k == 1 ? s.ground : s.z;
}

void Dedicated::wires() {
    sites_ = sites_of(world, world.ground().world().spawn.x, world.ground().world().spawn.z);
    Company::World w;
    w.world = &world;
    w.physics = &physics;
    w.sim = &sim;
    w.builds = &builds;
    w.mining = &mining;
    w.vessels = &vessels;
    w.items = &items;
    w.clock = &clock;
    w.host = &host;
    w.link = &link;
    w.feed = &feed;
    w.looks = &looks;
    w.lent = &lent;
    w.story = &story;
    w.script = &script;
    w.script_on = &script_ok;
    w.sites = &sites_;
    w.players = &players;
    company.wire(w);
    company.note = [this](const std::string& s) {
        // Somebody at the door who will not go away is not to fill the disk.
        if (s.compare(0, 6, "turned") == 0 && ++turned_ > 20) return;
        note(s);
    };
    company.enter = [this](Player& p) {
        p.surv.init(&items);
        p.stealth.set_tuning(items.stealth);
        players.push_back(&p);
    };
    company.left = [this] { if (save_in_ < 0.0) save_in_ = 2.0; };      // two who go together, once
    company.night_passes = [this] { weather_t_ += night_goes(clock, items); };
    host.frame_time = [this] { return float(played); };
    host.limits.tools = false;
    host.limits.pieces = 50000;
    host.limits.pieces_near = 800;
    host.limits.lying = 1500;
    host.limits.graves = 300;
    link.on_event = [](int, const Event&) {};

    Stores& s = stores_;
    s.world = &world;
    s.builds = &builds;
    s.mining = &mining;
    s.felling = &sim.felling;
    s.items = &items;
    s.creatures = &sim.creatures;
    s.suffering = &sim.afflicted;
    s.sim = &sim;
    s.looks = &looks;
    s.vessels = &vessels;
    feed.init(s, link);

    Deeds::World d;
    d.world = &world;
    d.sim = &sim;
    d.builds = &builds;
    d.prefabs = &prefabs_;
    d.mining = &mining;
    d.items = &items;
    d.clock = &clock;
    deeds.init(d);
    deeds.bolt = [this](float x, float z) { company.bolt(x, z); };
    deeds.seen = [this](const float feet[3], const float head[3]) {
        (void)feet;
        for (const Player* p : players) if (p->on_foot && sim.could_see(p->feet, p->yaw, head)) return true;
        return false;
    };
    deeds.arrived = [this](const std::string& kind, uint32_t id, const float at[3]) { if (script_ok) script.creature_arrived(kind, id, at); };

    progress::Verbs v;
    deeds.verbs(v);
    v.players_within = [this](const float pos[3], float r) {
        std::vector<int> out;
        for (const Player* p : players) {
            const float dx = p->feet[0] - pos[0], dy = p->feet[1] - pos[1], dz = p->feet[2] - pos[2];
            if (p->on_foot && dx * dx + dy * dy + dz * dz <= r * r) out.push_back(p->id);
        }
        return out;
    };
    v.player_pos = [this](int who, float out[3]) {
        const Player* p = company.of(who);
        if (!p || !p->on_foot) return false;
        for (int k = 0; k < 3; ++k) out[k] = p->feet[k];
        return true;
    };
    v.say = [this](int who, const std::string& text) { if (Player* p = company.of(who)) p->said.push_back(text); };
    // What it does to a person is story.h's, for every one of them.
    v.give = [this](int who, const std::string& item, int count, std::string& why) {
        const int it = items.find(item);
        if (it < 0) { why = "items.json does not list '" + item + "'"; return -1; }
        if (!story.with(who)) { why = "no such player"; return -1; }
        return count > 0 ? story.give(who, it, count) : 0;
    };
    v.take = [this](int who, const std::string& item, int count) { const int it = items.find(item); return it < 0 || count <= 0 ? 0 : story.take(who, it, count); };
    v.carries = [this](int who, const std::string& item) { return story.carries(who, items.find(item)); };
    v.held = [this](int who, const std::string& item) { return story.held(who, items.find(item)); };
    v.mark = [this](int who, const float pos[3], const std::string& label, const std::string& kind, uint32_t site, bool own) { story.mark(who, pos, label, kind, site, own); };
    v.marked_site = [this](int who, uint32_t site) { return story.marked(who, site); };
    v.journal = [this](int who, const std::string& text) { story.journal(who, text); };
    v.player_wrote = [this](int who, const std::string& key) { story.noted(who, key); };
    v.player_state = [this](int who) { return story.notes(who); };
    v.explored = [this](int who, const float pos[3]) { return story.explored(who, pos); };
    v.after = [this] { story.flush(); };
    v.dialogue_start = [this](int who, const std::string& id, uint32_t creature, const float at[3], std::string& why) {
        if (!words_.find(id)) { why = "dialogue.json has no conversation '" + id + "'"; return false; }
        const mobs::Mob* m = creature ? sim.creatures.find_live(creature) : nullptr;
        return story.talk(who, id, creature, m ? m->pos : at);
    };
    v.guide_visit = [this](int who, const std::string& id, std::string& why) {
        if (story.visit(who, id)) return true;
        why = "the visit '" + id + "' is already asked for";
        return false;
    };
    script.set_dialogue(&words_);
    std::string err;
    script_ok = script.init("game/scripts/progression.lua", &meanings_, &sites_, &state, v, err);
    if (!script_ok) note("THE STORY IS OFF: " + err);
    Story::World sw;
    sw.script = &script;
    sw.meanings = &meanings_;
    sw.sites = &sites_;
    sw.words = &words_;
    sw.items = &items;
    sw.creatures = &sim.creatures;
    sw.kinds = &sim.table;
    story.init(sw);
}

// The sky there is as the world wakes: by the odds of where it starts, as a game's is.
void Dedicated::start_weather() {
    int bio[4];
    float bw[4];
    const worldgen::SpawnPoint& s = world.ground().world().spawn;
    const int n = worldgen::biome_mix(world.ground().world(), world.ground().params(), s.x, s.z, bio, bw);
    world.weather().draw_start(world.weather().climate_of(bio, bw, n), weather_t_, any_number());
    world.update_weather(weather_t_);
}

// --- going on --------------------------------------------------------------------------------------

Points Dedicated::round() const {
    Points r;
    for (const Player* p : players) r.push_back({{p->feet[0], p->feet[1], p->feet[2]}});
    return r;
}

void Dedicated::frame(double dt) {
    using Clock = std::chrono::steady_clock;
    const Clock::time_point a = Clock::now();
    company.frame(float(dt));
    link.update(float(dt));
    company.elsewhere();
    if (awake() && held) feed.update(float(dt), 0.0f);
    else if (awake()) {
        if (!was_awake_) note("somebody is in: the world goes on, day " + std::to_string(clock.day()));
        step(float(dt));
    } else if (was_awake_) {
        note("nobody is in: the world stands still, day " + std::to_string(clock.day()));
        // The sea and the wind are functions of the seconds there have been, and lose their
        // smoothness as those grow: they begin again where nobody sees it.
        if (weather_t_ > 4.0 * 3600.0) { weather_t_ = 0.0; start_weather(); }
    }
    was_awake_ = awake();
    if (awake()) since_save_ += dt;
    if (save_in_ >= 0.0 && (save_in_ -= dt) < 0.0) save();
    else if (since_save_ > double(config.autosave_min) * 60.0) save();
    listen_for_orders(dt);
    if ((turned_t_ += dt) > 600.0) {
        if (turned_ > 20) note("... and " + std::to_string(turned_ - 20) + " more turned away");
        turned_t_ = 0.0;
        turned_ = 0;
    }
    const float ms = std::chrono::duration<float, std::milli>(Clock::now() - a).count();
    ms_sum_ += ms;
    ms_worst_ = (std::max)(ms_worst_, ms);
    if (ms > 1000.0f * float(kStep)) ++took.late;
    if (++ms_n_ >= 900) {
        took.ms = ms_sum_ / float(ms_n_);
        took.worst = ms_worst_;
        ms_sum_ = ms_worst_ = 0.0f;
        ms_n_ = 0;
        const double wall = std::chrono::duration<double>(Clock::now().time_since_epoch()).count(), used = cpu ? cpu() : 0.0;
        if (wall_was_ > 0.0) took.cores = float((used - cpu_was_) / (std::max)(0.001, wall - wall_was_));
        wall_was_ = wall;
        cpu_was_ = used;
    }
}

void Dedicated::step(float dt) {
    played += double(dt);
    weather_t_ += double(dt);
    if (!host.night.passing()) clock.run(dt);
    world.set_game_time(clock.seconds());
    world.update_weather(weather_t_);
    company.senses(dt);
    deeds.run_digs();

    SeaParams sea;
    sea.on = true;
    sea.level = world.ground().params().sea_level;
    sea.state = world.sea_state();
    sea.sea = world.sea();
    sea.swash = world.swash();
    sea.time = float(weather_t_);
    physics.set_sea(sea);
    vessels.set_dry_level(sea.level + sea.swash.runup);
    helm.follow(vessels, 0, [this](uint32_t id, Tracks::Seen& to) { return feed.bodies.vessel_drawn(id, to); }, dt);
    for (const Player* p : players) if (p->deck) vessels.load(p->deck, p->feet, 70.0f);
    vessels.step(dt);
    vessels.sunk().clear();
    vessels.rams().clear();
    vessels.thrown().clear();
    hulls.follow(vessels, physics, dt);

    std::vector<std::array<float, 2> > flat;
    for (const Player* p : players) flat.push_back({{p->feet[0], p->feet[2]}});
    world.keep_round(flat);
    world.stream_rocks(0.0f, 0.0f, 0.0f, false);
    world.stream_trees(0.0f, 0.0f, 0.0f, false);
    world.stream_forage(0.0f, 0.0f, 0.0f, false);
    world.settle_on_ground(float(played), false);
    sim.felling.stream(flat);
    sim.step_fires(dt);
    std::vector<float> changed;
    builds.take_changed(changed);
    for (size_t i = 0; i + 5 < changed.size(); i += 6) sim.nav.invalidate_box(&changed[i], &changed[i + 3]);
    const Points at = round();
    ground.update(at);
    builds.update(at);
    sim.stream_nav(flat);
    creatures(dt);
    deeds.run_arrivals();

    std::vector<TreeFelling::Body> under;
    std::vector<Drops::Target> to;
    Points stood;
    for (const Player* p : players) {
        if (!p->on_foot) continue;
        TreeFelling::Body b;
        b.player = p->id;
        Drops::Target t;
        t.player = p->id;
        for (int k = 0; k < 3; ++k) b.feet[k] = t.at[k] = p->feet[k];
        b.radius = physics.character_radius();
        if (p->crouch) b.height = PhysicsWorld::kCrouchHeight;
        t.at[1] += 0.94f;
        under.push_back(b);
        to.push_back(t);
        if (ground.has(p->feet[0], p->feet[2])) stood.push_back({{p->feet[0], p->feet[1], p->feet[2]}});
    }
    sim.felling.set_players(under);
    lent.step(dt, feed.time());
    sim.step_bodies(dt, dt);
    thrown.step(dt, stood);
    sim.felling.clear_player_hits();             // a tree on somebody is theirs to feel, as a blow is
    host.carry(dt, to, [this](int id, const Event& e) { link.tell(id, e); });
    feed.update(dt, host.night.passing() ? 0.0f : clock.rate());
}

void Dedicated::creatures(float dt) {
    (void)dt;
    Simulation::Frame f;
    f.now = clock.seconds();
    for (const Player* p : players) {
        if (!p->on_foot) continue;
        const std::array<float, 3> at = {{p->feet[0], p->feet[1], p->feet[2]}};
        f.round.push_back(at);
        if (ground.has(at[0], at[2])) f.bodies.push_back(at);
        mobs::Minds::Player m;
        m.id = p->id;
        m.present = true;
        for (int k = 0; k < 3; ++k) m.feet[k] = p->feet[k];
        m.level_db = p->stealth.level_db();
        m.visibility = p->stealth.visibility();
        m.lux = p->stealth.lux();
        m.cover = p->stealth.cover();
        m.cover_rule = p->stealth.tuning().grass_rule;
        f.players.push_back(m);
    }
    f.env.ground = [this](float x, float z, float& y) { return sim.ground(x, z, y); };
    f.env.biome_weight = [this](float x, float z, int b) { return sim.biome_weight(x, z, b); };
    f.env.slope = [this](float x, float z) { return sim.slope(x, z); };
    f.env.trees_within = [this](float x, float z, float r) { return sim.trees_within(x, z, r); };
    f.env.build_within = [this](float x, float z, float r) { return sim.build_within(x, z, r); };
    f.env.visible = [this](const float[3], const float head[3]) {
        for (const Player* p : players) if (p->on_foot && sim.could_see(p->feet, p->yaw, head)) return true;
        return false;
    };
    sim.step(f, [this](float h) { sim.fight(h, [](const mobs::Combat::Blow&) {}); });
}

bool Dedicated::save() {
    save_in_ = -1.0;
    since_save_ = 0.0;
    const auto a = std::chrono::steady_clock::now();
    sim.pay_all();
    std::string err;
    if (!save_files_whole(files(), dir(), config.world, err)) {
        note("NOT SAVED: " + err);
        tell_all("The server could not save the world: tell whoever keeps it");
        since_save_ = (std::max)(0.0, double(config.autosave_min) * 60.0 - 60.0);      // again in a minute
        return false;
    }
    company.saved();
    char b[96];
    std::snprintf(b, sizeof b, "saved in %.0f ms, day %d", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count(), clock.day());
    note(b);
    return true;
}

void Dedicated::close() {
    if (!open_) return;
    open_ = false;
    tell_all("The server is stopping");
    company.frame(0.0f);
    save();
    company.close();
    note("stopped");
}

void Dedicated::tell_all(const std::string& line) { for (Player* p : players) p->said.push_back(line); }

// --- orders ------------------------------------------------------------------------------------------

std::string Dedicated::order(const std::string& words) {
    const std::string t = trimmed(words);
    const size_t sp = t.find(' ');
    const std::string verb = lower(t.substr(0, sp)), rest = sp == std::string::npos ? "" : trimmed(t.substr(sp));
    // By name or by number.
    const auto who = [&]() -> int {
        for (const auto& p : company.joined) if (std::to_string(p->id) == rest) return p->id;
        for (const auto& p : company.joined) if (lower(p->name) == lower(rest)) return p->id;
        return 0;
    };
    const auto keep_bans = [&] {
        std::string all;
        for (const auto& b : bans_) all += b.first + " " + b.second + "\n";
        return write_private(config.home + "/bans.txt", all);
    };
    char b[256];
    if (verb == "who" || verb == "status") {
        std::string s;
        std::snprintf(b, sizeof b, "%s, day %d %02d:%02d, %zu of %d in, %s\n", config.world.c_str(), clock.day(), int(clock.hour()), int(clock.hour() * 60.0f) % 60, here(), config.players,
                      awake() ? "going on" : "standing still");
        s = b;
        for (const auto& p : company.joined) {
            const Transport::Quality q = company.party.quality(p->id);
            std::snprintf(b, sizeof b, "  %d  %-24s %s  %.0f ms, %.1f%% lost, at %.0f %.0f %.0f\n", p->id, p->name.c_str(), company.party.address(p->id).c_str(), double(q.ping_s) * 1000.0,
                          double(q.lost) * 100.0, double(p->feet[0]), double(p->feet[1]), double(p->feet[2]));
            s += b;
        }
        double out = 0.0, in = 0.0;
        for (const auto& p : company.joined) { const Transport::Quality q = company.party.quality(p->id); out += double(q.out) / 1024.0; in += double(q.in) / 1024.0; }
        std::snprintf(b, sizeof b, "a step %.2f ms, %.1f at worst, %llu late in all; %.2f of a processor; %.0f MB; %.1f KB/s out, %.1f in; %zu creatures, %zu pieces, %zu lying\n", double(took.ms), double(took.worst),
                      static_cast<unsigned long long>(took.late), double(took.cores), memory ? double(memory()) / 1048576.0 : 0.0, out, in, sim.creatures.live().size(), builds.pieces().size(), world.drops().drops().size());
        return s + b;
    }
    if (verb == "say") { if (rest.empty()) return "say what?"; tell_all(rest); return "said to " + std::to_string(players.size()); }
    if (verb == "save") return save() ? "saved" : "NOT saved: see the log";
    if (verb == "stop") { stopping = true; return "stopping"; }
    if (verb == "kick" || verb == "ban") {
        const int id = who();
        if (!id) return "nobody in is called '" + rest + "'";
        const std::string name = company.party.name(id), address = company.party.address(id);
        if (verb == "ban") {
            bans_[address] = name;
            if (!keep_bans()) return "cannot write bans.txt";
        }
        company.party.send_away(id, verb == "ban" ? "you are not let in here" : "you were sent away");
        note(verb + (verb == "ban" ? "ned " : "ed ") + name + ", " + address);
        return name + " is out" + (verb == "ban" ? ", and nobody from " + address + " comes in" : "");
    }
    if (verb == "unban") {
        if (!bans_.erase(rest)) return "nobody is banned at '" + rest + "'";
        return keep_bans() ? rest + " may come in again" : "cannot write bans.txt";
    }
    if (verb == "bans") {
        std::string s;
        for (const auto& x : bans_) s += x.first + "  " + x.second + "\n";
        return s.empty() ? "nobody is banned" : s;
    }
    if (tests) { const std::string s = test_order(verb, rest); if (!s.empty()) return s; }
    return "orders: who, say <words>, kick <name or number>, ban <name or number>, unban <address>, bans, save, stop";
}

std::string Dedicated::test_order(const std::string& verb, const std::string& rest) {
    if (verb == "hold") { held = true; return "held"; }
    if (verb == "go") { held = false; return "going on"; }
    if (verb == "quiet") { sim.table.spawns.clear(); return "nothing comes of itself"; }
    double a = 0.0, b = 0.0;
    char what[64] = "";
    if (verb == "hour" && std::sscanf(rest.c_str(), "%lf", &a) == 1) { clock.set(std::floor(clock.seconds() / 86400.0) * 86400.0 + a * 3600.0); return "it is"; }
    if (verb == "spawn" && std::sscanf(rest.c_str(), "%63s %lf %lf", what, &a, &b) == 3) {
        const int kind = sim.table.find(what);
        const float x = float(a), z = float(b), p[3] = {x, world.ground_below(x, z, world.ground().height(x, z) + 3.0f), z};
        return kind >= 0 && sim.creatures.spawn_at(kind, p, 0.0f, clock.seconds()) ? "there it is" : "no";
    }
    if (verb == "creatures") {
        std::string s;
        for (const mobs::Mob& m : sim.creatures.live()) {
            char l[160];
            std::snprintf(l, sizeof l, "%s %u at %.1f %.1f %.1f, health %.0f, state %d; ", sim.table.kinds[size_t(m.kind)].id.c_str(), m.id, double(m.pos[0]), double(m.pos[1]), double(m.pos[2]), double(m.health), int(m.state));
            s += l;
        }
        return s.empty() ? "none" : s;
    }
    if (verb == "facts") {
        std::vector<std::string> all;
        const float at[2] = {world.ground().world().spawn.x, world.ground().world().spawn.z};
        facts(stores_, at, 100.0f, all);
        std::string text;
        for (const std::string& s : all) text += s + "\n";
        return write_private(rest, text) ? "written" : "not written";
    }
    return "";
}

void Dedicated::listen_for_orders(double dt) {
    if ((look_ += dt) < 0.25) return;
    look_ = 0.0;
    const std::string in = config.home + "/tell/order.txt";
    if (!saves::file_exists(in)) return;
    std::vector<std::string> l;
    read_lines(in, l);
    std::error_code ec;
    std::filesystem::remove(in, ec);
    if (ec || l.size() < 2) return;              // it would be done again, for ever
    write_private(config.home + "/tell/answer.txt", l[0] + "\n" + order(l[1]));
}

bool Lock::take(const std::string& home, std::string& err) {
    // The system lets go of it however the program ends.
    path_ = home + "/running";
#ifdef _WIN32
    file_ = _fsopen(path_.c_str(), "w", _SH_DENYRW);
#else
    file_ = std::fopen(path_.c_str(), "a");
    if (file_ && flock(fileno(file_), LOCK_EX | LOCK_NB) != 0) { std::fclose(file_); file_ = nullptr; }
#endif
    if (!file_) err = "a server runs with " + home + " already";
    return file_ != nullptr;
}
Lock::~Lock() { if (file_) std::fclose(file_); }

bool tell_server(const std::string& home, const std::string& words, std::string& answer) {
    const std::string in = home + "/tell/order.txt", out = home + "/tell/answer.txt", mark = std::to_string(any_number());
    if (!write_private(in, mark + "\n" + words + "\n")) { answer = "cannot write " + in; return false; }
    for (int i = 0; i < 100; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        std::vector<std::string> l;
        if (!read_lines(out, l) || l.empty() || l[0] != mark) continue;
        for (size_t k = 1; k < l.size(); ++k) answer += l[k] + "\n";
        return true;
    }
    std::error_code ec;
    std::filesystem::remove(in, ec);
    answer = "no server that runs with " + home + " answers";
    return false;
}

}  // namespace server
}  // namespace engine
