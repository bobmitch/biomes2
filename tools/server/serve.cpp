// ---------------------------------------------------------------------------
// THE SERVER ITSELF, run by a person or by systemd (docs/server.md; engine/server/dedicated.h
// is what it does):
//
//   server --home <folder> [--set key=value]... [--game <folder>] [--seconds <n>]
//   server --tell <folder> "<order>"
//   server --crowd <address> <how many> together|apart <seconds>     to measure one with
//
// It runs until it is told to stop, by Ctrl-C, SIGTERM or `--tell <folder> stop`, and saves
// before it does. `--set` is a line of server.cfg for this once. `--game`: where game/ and
// worldgen/ are, if not here.
// ---------------------------------------------------------------------------
#include "engine/server/dedicated.h"
#include "engine/player/items.h"
#include "engine/save/saves.h"
#include "engine/world/seed_ground.h"
#include "tools/server/caller.h"
#include "worldgen/generator_version.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#else
#include <unistd.h>
#endif

namespace {

std::atomic<int> g_stop{0};
void on_signal(int s) {
    g_stop = s ? s : 1;
    std::signal(s, on_signal);
}

size_t memory_now() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS m = {};
    return K32GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof m) ? size_t(m.WorkingSetSize) : 0;
#else
    unsigned long long whole = 0, here = 0;
    if (FILE* f = std::fopen("/proc/self/statm", "r")) {
        if (std::fscanf(f, "%llu %llu", &whole, &here) != 2) here = 0;
        std::fclose(f);
    }
    return size_t(here) * size_t(sysconf(_SC_PAGESIZE));
#endif
}

double cpu_now() {
#ifdef _WIN32
    FILETIME made, gone, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &made, &gone, &kernel, &user)) return 0.0;
    const auto s = [](const FILETIME& t) { return double((static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime) * 1.0e-7; };
    return s(kernel) + s(user);
#else
    return double(std::clock()) / double(CLOCKS_PER_SEC);         // every thread's
#endif
}

// To whoever watches, or the journal; and in the home folder's own log.
void say(const std::string& line) {
    char at[32];
    const std::time_t now = std::time(nullptr);
    std::strftime(at, sizeof at, "%Y-%m-%d %H:%M:%S", std::localtime(&now));
    const std::string all = std::string(at) + "  " + line;
    std::printf("%s\n", all.c_str());
    std::fflush(stdout);
    engine::saves::log_line("server.log", all);
}

}  // namespace

// PEOPLE WHO ARE NOT THERE, to see what so many cost a server: they walk, look about, swing and
// dig, all together about the start or each off a way of their own. What it costs is for the server
// to say (`--tell <home> who`); what comes down their lines is said here.
int crowd(const std::string& at, int n, bool apart, double seconds) {
    using namespace engine::server;
    using Clock = std::chrono::steady_clock;
    std::string err;
    const char* word = std::getenv("BIOMES_JOIN_PASSWORD");
    const Terms ours = terms_here(uint32_t(worldgen::kGeneratorVersion), "");
    std::vector<std::unique_ptr<Caller> > all;
    engine::SeedGround ground;
    bool built = false;
    const auto wait = [&](Caller& c) {
        const Clock::time_point t0 = Clock::now();
        while (c.guest.is() == Guest::Is::Calling && Clock::now() - t0 < std::chrono::seconds(12)) {
            for (auto& a : all) a->update(0.01f);
            if (all.empty() || all.back().get() != &c) c.update(0.01f);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return c.guest.is() == Guest::Is::Welcome;
    };
    for (int i = 0; i < n; ++i) {
        all.emplace_back(new Caller);
        Caller& c = *all.back();
        c.name = "Walker " + std::to_string(i + 1);
        if (!c.guest.call(at, ours, c.name, err, word ? word : "") || !wait(c)) { std::printf("%s cannot come in: %s%s\n", c.name.c_str(), err.c_str(), c.guest.why().c_str()); return 1; }
        if (!built && !ground.build(c.guest.welcome().seed, err)) { std::printf("%s\n", err.c_str()); return 1; }
        built = true;
        const worldgen::SpawnPoint& s = ground.world().spawn;
        const float to[3] = {s.x, ground.height(s.x, s.z), s.z};
        c.enter(to);
    }
    const int pick = [] { engine::player::ItemTable t; std::string e; return t.load("game/data/items.json", e) ? t.find("copper_pick") : -1; }();
    const worldgen::SpawnPoint& s = ground.world().spawn;
    Clock::time_point was = Clock::now();
    double t = 0.0, said = 0.0, out = 0.0, in = 0.0;
    int seen = 0;
    while (t < seconds && !g_stop) {
        const Clock::time_point now = Clock::now();
        const float dt = std::chrono::duration<float>(now - was).count();
        was = now;
        t += double(dt);
        for (int i = 0; i < n; ++i) {
            Caller& c = *all[size_t(i)];
            const double a = 6.283185 * double(i) / double(n) + (apart ? 0.0 : t * 0.35), r = apart ? (std::min)(7.0 * t, 900.0) : 12.0;
            const float x = s.x + float(r * std::sin(a)), z = s.z + float(r * std::cos(a));
            c.speed = dt > 0.0f ? (std::min)(8.0f, std::hypot(x - c.at[0], z - c.at[2]) / dt) : 0.0f;
            c.at[0] = x;
            c.at[2] = z;
            c.at[1] = (std::max)(ground.height(x, z), ground.params().sea_level - 1.3f);
            c.update(dt);
            if (c.in && c.guest.is() == Guest::Is::Over) { std::printf("%s is out: %s\n", c.name.c_str(), c.guest.why().c_str()); return 1; }
            // A hole every few seconds.
            if (pick >= 0 && int((t + i) / 5.0) != int((t + i - double(dt)) / 5.0)) {
                Request q = c.asking(Ask::Dig);
                q.point[1] = std::floor(ground.height(x, z) * 2.0f) * 0.5f;
                q.point[0] = std::floor(x * 2.0f) * 0.5f;
                q.point[2] = std::floor(z * 2.0f) * 0.5f;
                for (int k = 0; k < 3; ++k) q.hit[k] = q.point[k];
                q.dir[0] = q.dir[2] = 0.0f;
                q.dir[1] = -1.0f;
                q.radius = 0.5f;
                q.item = pick;
                c.link.ask(c.id, q, nullptr);
            }
        }
        if (t - said > 1.0) {
            said = t;
            if (t > 0.5 * seconds) { ++seen; for (const auto& c : all) { out += double(c->guest.quality().out) / 1024.0; in += double(c->guest.quality().in) / 1024.0; } }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
    }
    if (seen) std::printf("%d %s for %.0f s: each is sent %.1f KB/s and sends %.1f, in the second half\n", n, apart ? "apart" : "together", t, in / double(seen * n), out / double(seen * n));
    for (auto& c : all) c->guest.leave();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    return 0;
}

int serve(int argc, char** argv) {
    using namespace engine::server;
    if (argc >= 6 && std::string(argv[1]) == "--crowd") return crowd(argv[2], (std::max)(1, std::atoi(argv[3])), std::string(argv[4]) == "apart", std::atof(argv[5]));
    std::string home, game, order;
    std::vector<std::string> sets;
    double seconds = 0.0;
    bool telling = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool more = i + 1 < argc;
        if (a == "--home" && more) home = argv[++i];
        else if (a == "--tell" && more) { telling = true; home = argv[++i]; }
        else if (a == "--set" && more) sets.push_back(argv[++i]);
        else if (a == "--game" && more) game = argv[++i];
        else if (a == "--seconds" && more) seconds = std::atof(argv[++i]);
        else if (telling && a.compare(0, 2, "--") != 0) order += (order.empty() ? "" : " ") + a;
        else { std::fprintf(stderr, "what is %s?\n", a.c_str()); return 2; }
    }
    std::error_code ec;
    home = std::filesystem::absolute(home, ec).generic_string();
    if (telling) {
        std::string answer;
        const bool ok = tell_server(home, order.empty() ? "help" : order, answer);
        std::printf("%s%s", answer.c_str(), !answer.empty() && answer.back() == '\n' ? "" : "\n");
        return ok ? 0 : 1;
    }
    if (!game.empty()) {
        std::filesystem::current_path(game, ec);
        if (ec) { std::fprintf(stderr, "--game %s: %s\n", game.c_str(), ec.message().c_str()); return 2; }
    }
    if (!engine::saves::file_exists("game/data/items.json")) {
        std::fprintf(stderr, "game/data is not here: run it from the game's folder, or say --game <folder>\n");
        return 2;
    }

    Config c;
    c.home = home;
    std::string err;
    bool made = false;
    if (!load_config(c, err, made)) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }
    for (const std::string& s : sets) if (!set_config(c, s, err)) { std::fprintf(stderr, "--set %s: %s\n", s.c_str(), err.c_str()); return 2; }
    // Two over one world would each save over the other.
    Lock lock;
    if (!lock.take(home, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 3; }

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
#ifdef SIGBREAK
    std::signal(SIGBREAK, on_signal);
#endif
#ifdef SIGHUP
    std::signal(SIGHUP, on_signal);
#endif
#ifdef SIGPIPE
    std::signal(SIGPIPE, SIG_IGN);
#endif

    std::unique_ptr<Dedicated> s(new Dedicated);
    s->say = say;
    s->memory = memory_now;
    s->cpu = cpu_now;
    s->tests = std::getenv("BIOMES_SERVER_TEST") != nullptr;
    engine::saves::set_log_dir(home + "/logs");
    engine::saves::make_dirs(home + "/logs");
    say("starting, in " + home);
    if (made) say("server.cfg is new: the password is in it, and so is all else there is to choose");
    if (!s->open(c, err)) {
        say("CANNOT START: " + err);
        return 1;
    }
    using Clock = std::chrono::steady_clock;
    const auto step = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(kStep));
    Clock::time_point next = Clock::now();
    double t = 0.0;
    while (!g_stop && !s->stopping && (seconds <= 0.0 || t < seconds)) {
        // Sixty times a second with somebody in; with nobody there is only the door to mind.
        const int n = s->awake() || s->company.party.coming() > 0 ? 1 : 3;
        s->frame(kStep * n);
        t += kStep * n;
        next += step * n;
        if (Clock::now() > next + 15 * step) next = Clock::now();       // it does not run after what it has lost
        std::this_thread::sleep_until(next);
    }
    s->close();
    return 0;
}
