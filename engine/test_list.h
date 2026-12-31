#pragma once
// THE TESTS, one list (docs/fastertests.md). A mode asked for by name on the command line:
//
//   engine.exe --<name> [...] [--only <section>[,<section>]]
//
// A row says what a runner has to know and the program itself uses, and the function it runs.
// THIS IS THE ONE WAY A TEST IS FOUND: main.cpp asks test_asked and knows no test by name. A new
// one is a function in an .inl beside its feature, included by main.cpp, and a row here.
//
// Names are matched WHOLE: --fell is not found in --fell-chain, nor --only in --pose-only. With
// two of them on one command line the first ROW is the one that runs.

#include <cstring>
#include <string>
#include <vector>

namespace engine {

// What a test is given: the window, the command line, and what WinMain has already read out of it.
struct TestRun {
    HWND hwnd = nullptr;
    const char* cmdline = "";
    std::string hl;                 // the command line again, as a string
    std::string shot_path;          // --shot's
    double shot_altitude = 0.0;
    bool   sea_shot = false, have_cam = false;
    float  cam[5] = {0, 0, 0, 0, 0};   // --cam's: x y z yaw pitch
    bool   debug_layer = false, no_lod_hold = false;
    bool   dig_save = false, dig_verify = false;
    double dig_seconds = 0.0, overhang_seconds = 0.0, swim_seconds = 0.0, walk_seconds = 0.0, flight_seconds = 0.0;
    bool   flight_vsync = false;
    int    stress_n = 0;            // --build-stress's pieces
};

}  // namespace engine

namespace {   // main.cpp's: each is defined in an .inl it includes
typedef int TestFn(const engine::TestRun&);
TestFn run_sky_report, run_sea_report, run_check_dialect,
       run_craft_test, run_server_test, run_join_test, run_skills_test, run_audio_test,
       run_shot, run_normal_check, run_blend_report, run_band_report, run_probe_field,
       run_dig_save, run_dig_stress, run_dig, run_overhang, run_leak_test, run_lights_report,
       run_wildlife_test, run_bow_test, run_block_test, run_players_test, run_poise_test, run_dodge_test,
       run_commit_test, run_request_test, run_copy_test, run_throw_test, run_combat_test, run_satyr_test,
       run_move_test, run_crater_test, run_nav_report, run_mob_test, run_smoke_test, run_session_test,
       run_session_carry, run_progress_test, run_progress_carry, run_reload_test, run_guide_test,
       run_smith_test, run_boss_test, run_map_test, run_bush_test, run_survival_test,
       run_build_stress, run_build_test, run_dig_settle, run_fell_chain, run_fell, run_tab_test,
       run_dig_water, run_swim, run_ship_test, run_raft_test, run_dive_test, run_wake_test,
       run_float_test, run_hair_test, run_move_sheet, run_pose_sheet, run_walk, run_flight;

// A test that leaves shutting down to whoever ran it.
void test_over();
template <TestFn* F> int over(const engine::TestRun& args) {
    const int r = F(args);
    test_over();
    return r;
}
}  // namespace

namespace engine {

struct TestDef {
    // FIXED: every step is so much simulated time, so it may run as fast as it can and does not
    // wait for the display. WALL: it presents as it always did, by the clock unless it turns the
    // display's off itself. Some of these step a fixed time too, and are WALL only because nobody
    // has changed them: docs/fastertests.md lists them.
    enum Clock { Fixed, Wall };
    // How much of the game is up when it runs, each with all before it.
    //   NOTHING  not a window: the command line has been read, and that is all.
    //   WINDOW   a window nobody is shown. No device, no physics, no world.
    //   OPENING  as WINDOW, but the game's own window is on the screen, loading: these two start
    //            copies of the game, and are the only ones that do not count as headless.
    //   DEVICE   the renderer, physics, the world and every table; the window not shown.
    //   SHOWN    the window shown.
    //   LOADED   what is round the spawn has streamed in (load_world_for_test). Not for one that
    //            measures loading itself, or that times or photographs a scene of its own.
    enum Needs { Nothing, Window, Opening, Device, Shown, Loaded };
    const char* name;
    const char* sections;      // what --only may ask for, spaces between; "" is a test in one piece
    Needs needs;
    Clock clock;
    TestFn* run;
};

inline const TestDef* test_list(size_t& n) {
    typedef TestDef T;
    static const TestDef all[] = {
        {"sky-report",     "", T::Nothing, T::Wall,  run_sky_report},
        {"sea-report",     "", T::Nothing, T::Wall,  run_sea_report},
        {"check-dialect",  "", T::Nothing, T::Wall,  run_check_dialect},
        // (ADR-008 phase 1) asks the same question of the particle
        // substrate that --check-dialect asks of the field: does
        // engine/particles/environment.h mean the same thing to both compilers?
        // It runs the shared functions on both sides over one table of cases and
        // compares with a tolerance. It makes its own bare device -- no window,
        // no world, no renderer -- so it runs before any of them exist.
        {"env-probe",      "", T::Nothing, T::Wall,  [](const TestRun&) { return run_env_probe("build/env_probe.txt"); }},
        // (ADR-008 phase 2) is the particle table's own rules,
        // on a table it writes itself so the shipping data cannot move it. No
        // device, no world: it is JSON and validation.
        {"particle-test",  "", T::Nothing, T::Wall,  [](const TestRun&) { return run_particle_test("build/particle_test.txt"); }},

        {"craft-test",     "", T::Window,  T::Wall,  run_craft_test},
        // Two and more copies of the game, and no world here.
        {"server-test",    "", T::Opening, T::Wall,  run_server_test},
        {"join-test",      "door plays fights company sails logs story forages returns", T::Opening, T::Wall, run_join_test},
        {"skills-test",    "", T::Window,  T::Wall,  run_skills_test},
        {"audio-test",     "", T::Window,  T::Wall,  run_audio_test},

        // A still, and what is asked of one: --ambient-test, --translucent-test, --particle-burst,
        // --emitter-cycle, --mushroom-test, --adapt-test and the rest are --shot's own flags, and
        // do nothing without it.
        {"shot",           "", T::Device,  T::Wall,  run_shot},
        {"normal-check",   "", T::Device,  T::Wall,  run_normal_check},
        {"blend-report",   "", T::Device,  T::Wall,  run_blend_report},
        {"band-report",    "", T::Device,  T::Wall,  run_band_report},
        {"probe-field",    "", T::Device,  T::Wall,  run_probe_field},

        {"dig-save",       "", T::Shown,   T::Wall,  run_dig_save},
        {"dig-verify",     "", T::Shown,   T::Wall,  run_dig_save},
        {"dig-stress",     "", T::Shown,   T::Wall,  run_dig_stress},
        {"dig",            "", T::Shown,   T::Wall,  run_dig},
        {"overhang",       "", T::Shown,   T::Wall,  run_overhang},
        {"leak-test",      "", T::Shown,   T::Wall,  run_leak_test},
        {"lights-report",  "", T::Shown,   T::Wall,  run_lights_report},
        {"wildlife-test",  "", T::Loaded,  T::Wall,  over<run_wildlife_test>},
        {"bow-test",       "", T::Loaded,  T::Wall,  over<run_bow_test>},
        {"block-test",     "", T::Loaded,  T::Wall,  over<run_block_test>},
        {"players-test",   "", T::Loaded,  T::Wall,  over<run_players_test>},
        {"poise-test",     "", T::Loaded,  T::Wall,  over<run_poise_test>},
        {"poise-stills",   "", T::Loaded,  T::Wall,  over<run_poise_test>},
        {"dodge-test",     "", T::Loaded,  T::Wall,  over<run_dodge_test>},
        {"commit-test",    "", T::Loaded,  T::Wall,  over<run_commit_test>},
        // (docs/adr-036): what a player asks of the host, over a bad line.
        {"request-test",   "", T::Loaded,  T::Wall,  over<run_request_test>},
        // (docs/adr-036): a player's copy of the world drawn instead of the host's.
        {"copy-test",      "", T::Loaded,  T::Wall,  over<run_copy_test>},
        {"throw-test",     "", T::Loaded,  T::Wall,  over<run_throw_test>},
        {"combat-test",    "", T::Loaded,  T::Wall,  over<run_combat_test>},
        {"satyr-test",     "", T::Loaded,  T::Wall,  over<run_satyr_test>},
        {"move-test",      "", T::Loaded,  T::Wall,  over<run_move_test>},
        {"crater-test",    "", T::Shown,   T::Wall,  over<run_crater_test>},
        {"nav-report",     "", T::Loaded,  T::Wall,  over<run_nav_report>},
        {"mob-test",       "", T::Loaded,  T::Wall,  over<run_mob_test>},
        {"smoke-test",     "", T::Loaded,  T::Wall,  over<run_smoke_test>},
        {"session-test",   "", T::Loaded,  T::Wall,  over<run_session_test>},
        {"session-carry",  "", T::Shown,   T::Wall,  over<run_session_carry>},     // --session-test starts it
        {"progress-test",  "", T::Loaded,  T::Wall,  over<run_progress_test>},
        {"progress-carry", "", T::Shown,   T::Wall,  over<run_progress_carry>},    // --progress-test starts it
        // Needs the device and the world: the particle
        // pool and the build layer are half of what it swaps.
        {"reload-test",    "", T::Shown,   T::Wall,  over<run_reload_test>},
        {"guide-test",     "", T::Loaded,  T::Wall,  over<run_guide_test>},
        {"smith-test",     "", T::Loaded,  T::Wall,  over<run_smith_test>},
        {"boss-test",      "", T::Loaded,  T::Wall,  over<run_boss_test>},
        {"map-test",       "", T::Shown,   T::Wall,  over<run_map_test>},
        {"bush-test",      "", T::Loaded,  T::Wall,  over<run_bush_test>},
        {"survival-test",  "", T::Loaded,  T::Wall,  over<run_survival_test>},
        {"build-stress",   "", T::Shown,   T::Wall,  run_build_stress},
        {"build-test",     "", T::Loaded,  T::Fixed, run_build_test},
        {"dig-settle",     "", T::Shown,   T::Fixed, run_dig_settle},
        {"fell-chain",     "", T::Shown,   T::Fixed, run_fell_chain},
        {"fell",           "", T::Loaded,  T::Fixed, run_fell},
        {"fell-save",      "", T::Loaded,  T::Fixed, run_fell},
        {"fell-verify",    "", T::Loaded,  T::Fixed, run_fell},
        {"tab-test",       "", T::Shown,   T::Wall,  run_tab_test},
        {"dig-water",      "", T::Shown,   T::Fixed, run_dig_water},
        {"swim",           "", T::Shown,   T::Wall,  run_swim},
        {"ship-test",      "", T::Loaded,  T::Wall,  run_ship_test},
        {"raft-test",      "", T::Loaded,  T::Wall,  run_raft_test},
        {"dive-test",      "", T::Loaded,  T::Wall,  run_dive_test},
        {"wake-test",      "", T::Shown,   T::Wall,  run_wake_test},
        {"float-test",     "", T::Loaded,  T::Wall,  run_float_test},
        {"hair-test",      "", T::Shown,   T::Wall,  run_hair_test},
        {"move-sheet",     "", T::Shown,   T::Wall,  run_move_sheet},
        {"pose-sheet",     "", T::Shown,   T::Wall,  run_pose_sheet},
        {"walk",           "", T::Shown,   T::Wall,  run_walk},
        {"flight",         "", T::Shown,   T::Wall,  run_flight},
    };
    n = sizeof all / sizeof all[0];
    return all;
}

// The words of a command line, or of any list with `sep` between. Quotes are not part of one.
inline std::vector<std::string> test_words(const std::string& s, char sep = ' ') {
    std::vector<std::string> v;
    std::string w;
    for (char c : s + sep) {
        if (c == '"') continue;
        if (c != sep && c != '\t') w += c;
        else if (!w.empty()) { v.push_back(w); w.clear(); }
    }
    return v;
}
inline bool test_has(const std::vector<std::string>& v, const std::string& w) {
    for (const std::string& s : v) if (s == w) return true;
    return false;
}

inline const TestDef* test_asked(const std::string& cmdline) {
    const std::vector<std::string> words = test_words(cmdline);
    size_t n = 0;
    const TestDef* all = test_list(n);
    for (size_t i = 0; i < n; ++i) if (test_has(words, std::string("--") + all[i].name)) return &all[i];
    return nullptr;
}

// What --only names, commas between ("" with no --only: all of it). False, and why, for a section
// there is not, a test that has none, or an --only with nothing after it: asking for what does not
// exist is a failure, never a run of nothing.
inline bool test_only(const std::string& cmdline, std::string& only, std::string& why) {
    only.clear();
    const std::vector<std::string> words = test_words(cmdline);
    size_t at = 0;
    while (at < words.size() && words[at] != "--only") ++at;
    if (at == words.size()) return true;
    const TestDef* t = test_asked(cmdline);
    if (!t || !t->sections[0]) { why = std::string("--only: ") + (t ? std::string("--") + t->name + " has no sections" : "no test in the list was asked for"); return false; }
    const std::vector<std::string> want = test_words(at + 1 < words.size() ? words[at + 1] : std::string(), ',');
    const std::vector<std::string> have = test_words(t->sections);
    for (const std::string& w : want) if (!test_has(have, w)) { why = "--only " + w + ": --" + t->name + " has " + t->sections; return false; }
    if (want.empty()) { why = std::string("--only wants a section: ") + t->sections; return false; }
    for (const std::string& w : want) only += (only.empty() ? "" : ",") + w;
    return true;
}

}  // namespace engine
