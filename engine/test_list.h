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
//
// tools/tests/run.py runs them, each in a folder of its own, and knows no test by name either:
// it asks for this list (--list-tests).

#include <cstdio>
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
       run_build_stress, run_build_test, run_chest_test, run_dig_settle, run_fell_chain, run_fell, run_tab_test,
       run_dig_water, run_swim, run_ship_test, run_raft_test, run_dive_test, run_sponge_test, run_wake_test,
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
    // What a runner makes of it.
    //   CHECK    passes or fails, and may run beside others.
    //   ALONE    a check that goes by the wall clock or measures: with nothing else running.
    //   REPORT   writes down what it saw and asserts nothing, or not to be judged by: run when named.
    //   CHILD    only ever started by another test.
    enum Kind { Check, Alone, Report, Child };
    const char* name;
    const char* sections;      // what --only may ask for, spaces between; "" is a test in one piece
    Needs needs;
    Clock clock;
    Kind kind;
    TestFn* run;
};

// HOW A TEST IS RUN, where it is not just --<name>, one report build/<name, _ for ->.txt, and the
// exit code its failures. A test with rows here is run once for each, and by them alone.
struct TestRunDef {
    const char* test;          // the row above
    const char* name;          // what this run of it is called
    const char* args;          // after the program's name
    const char* report;        // what it must write, under build/, or it has not passed
    const char* said = "";     // words, | between: in the report they are a failure, whatever the
                               // exit code. For the few that write a verdict and return 0.
    const char* after = "";    // the run whose files it reads: straight after it, in the same folder
    int kind = -1;             // a TestDef::Kind, where it is not the test's own
};

inline const TestDef* test_list(size_t& n) {
    typedef TestDef T;
    static const TestDef all[] = {
        {"sky-report",     "", T::Nothing, T::Wall,  T::Check,  run_sky_report},
        {"sea-report",     "", T::Nothing, T::Wall,  T::Check,  run_sea_report},
        {"check-dialect",  "", T::Nothing, T::Wall,  T::Check,  run_check_dialect},
        // (ADR-008 phase 1) asks the same question of the particle
        // substrate that --check-dialect asks of the field: does
        // engine/particles/environment.h mean the same thing to both compilers?
        // It runs the shared functions on both sides over one table of cases and
        // compares with a tolerance. It makes its own bare device -- no window,
        // no world, no renderer -- so it runs before any of them exist.
        {"env-probe",      "", T::Nothing, T::Wall,  T::Check,  [](const TestRun&) { return run_env_probe("build/env_probe.txt"); }},
        // (ADR-008 phase 2) is the particle table's own rules,
        // on a table it writes itself so the shipping data cannot move it. No
        // device, no world: it is JSON and validation.
        {"particle-test",  "", T::Nothing, T::Wall,  T::Check,  [](const TestRun&) { return run_particle_test("build/particle_test.txt"); }},

        {"craft-test",     "", T::Window,  T::Wall,  T::Check,  run_craft_test},
        // Two and more copies of the game, and no world here.
        {"server-test",    "", T::Opening, T::Wall,  T::Alone,  run_server_test},
        {"join-test",      "door plays fights company sails logs story forages returns", T::Opening, T::Wall, T::Alone,  run_join_test},
        {"skills-test",    "", T::Window,  T::Wall,  T::Check,  run_skills_test},
        {"audio-test",     "", T::Window,  T::Wall,  T::Check,  run_audio_test},

        // A still, and what is asked of one: --ambient-test, --translucent-test, --particle-burst,
        // --emitter-cycle, --mushroom-test, --adapt-test and the rest are --shot's own flags, and
        // do nothing without it.
        {"shot",           "", T::Device,  T::Wall,  T::Report, run_shot},
        {"normal-check",   "", T::Device,  T::Wall,  T::Report, run_normal_check},
        {"blend-report",   "", T::Device,  T::Wall,  T::Report, run_blend_report},
        {"band-report",    "", T::Device,  T::Wall,  T::Report, run_band_report},
        {"probe-field",    "", T::Device,  T::Wall,  T::Report, run_probe_field},

        {"dig-save",       "", T::Shown,   T::Wall,  T::Report, run_dig_save},
        {"dig-verify",     "", T::Shown,   T::Wall,  T::Check,  run_dig_save},
        {"dig-stress",     "", T::Shown,   T::Wall,  T::Report, run_dig_stress},
        {"dig",            "", T::Shown,   T::Wall,  T::Report, run_dig},
        {"overhang",       "", T::Shown,   T::Wall,  T::Check,  run_overhang},
        {"leak-test",      "", T::Shown,   T::Wall,  T::Check,  run_leak_test},
        {"lights-report",  "", T::Shown,   T::Wall,  T::Report, run_lights_report},
        {"wildlife-test",  "", T::Loaded,  T::Wall,  T::Check,  over<run_wildlife_test>},
        {"bow-test",       "", T::Loaded,  T::Wall,  T::Check,  over<run_bow_test>},
        {"block-test",     "", T::Loaded,  T::Wall,  T::Check,  over<run_block_test>},
        {"players-test",   "", T::Loaded,  T::Wall,  T::Check,  over<run_players_test>},
        {"poise-test",     "", T::Loaded,  T::Wall,  T::Check,  over<run_poise_test>},
        {"poise-stills",   "", T::Loaded,  T::Wall,  T::Report, over<run_poise_test>},
        {"dodge-test",     "", T::Loaded,  T::Wall,  T::Check,  over<run_dodge_test>},
        {"commit-test",    "", T::Loaded,  T::Wall,  T::Check,  over<run_commit_test>},
        // (docs/adr-036): what a player asks of the host, over a bad line.
        {"request-test",   "", T::Loaded,  T::Wall,  T::Check,  over<run_request_test>},
        // (docs/adr-036): a player's copy of the world drawn instead of the host's.
        {"copy-test",      "", T::Loaded,  T::Wall,  T::Check,  over<run_copy_test>},
        {"throw-test",     "", T::Loaded,  T::Wall,  T::Check,  over<run_throw_test>},
        {"combat-test",    "", T::Loaded,  T::Wall,  T::Check,  over<run_combat_test>},
        {"satyr-test",     "", T::Loaded,  T::Wall,  T::Check,  over<run_satyr_test>},
        {"move-test",      "", T::Loaded,  T::Wall,  T::Check,  over<run_move_test>},
        {"crater-test",    "", T::Shown,   T::Wall,  T::Report, over<run_crater_test>},
        {"nav-report",     "", T::Loaded,  T::Wall,  T::Check,  over<run_nav_report>},
        {"mob-test",       "", T::Loaded,  T::Wall,  T::Check,  over<run_mob_test>},
        {"smoke-test",     "", T::Loaded,  T::Wall,  T::Check,  over<run_smoke_test>},
        {"session-test",   "", T::Loaded,  T::Wall,  T::Check,  over<run_session_test>},
        {"session-carry",  "", T::Shown,   T::Wall,  T::Child,  over<run_session_carry>},     // --session-test starts it
        {"progress-test",  "", T::Loaded,  T::Wall,  T::Check,  over<run_progress_test>},
        {"progress-carry", "", T::Shown,   T::Wall,  T::Child,  over<run_progress_carry>},    // --progress-test starts it
        // Needs the device and the world: the particle
        // pool and the build layer are half of what it swaps.
        {"reload-test",    "", T::Shown,   T::Wall,  T::Check,  over<run_reload_test>},
        {"guide-test",     "", T::Loaded,  T::Wall,  T::Check,  over<run_guide_test>},
        {"smith-test",     "", T::Loaded,  T::Wall,  T::Check,  over<run_smith_test>},
        {"boss-test",      "", T::Loaded,  T::Wall,  T::Check,  over<run_boss_test>},
        {"map-test",       "", T::Shown,   T::Wall,  T::Check,  over<run_map_test>},
        {"bush-test",      "", T::Loaded,  T::Wall,  T::Check,  over<run_bush_test>},
        {"survival-test",  "", T::Loaded,  T::Wall,  T::Check,  over<run_survival_test>},
        {"build-stress",   "", T::Shown,   T::Wall,  T::Report, run_build_stress},
        {"build-test",     "", T::Loaded,  T::Fixed, T::Check,  run_build_test},
        {"chest-test",     "", T::Loaded,  T::Wall,  T::Check,  over<run_chest_test>},
        {"dig-settle",     "", T::Shown,   T::Fixed, T::Check,  run_dig_settle},
        {"fell-chain",     "", T::Shown,   T::Fixed, T::Check,  run_fell_chain},
        {"fell",           "", T::Loaded,  T::Fixed, T::Check,  run_fell},
        {"fell-save",      "", T::Loaded,  T::Fixed, T::Check,  run_fell},
        {"fell-verify",    "", T::Loaded,  T::Fixed, T::Check,  run_fell},
        {"tab-test",       "", T::Shown,   T::Wall,  T::Check,  run_tab_test},
        {"dig-water",      "", T::Shown,   T::Fixed, T::Check,  run_dig_water},
        {"swim",           "", T::Shown,   T::Wall,  T::Check,  run_swim},
        {"ship-test",      "", T::Loaded,  T::Wall,  T::Check,  run_ship_test},
        {"raft-test",      "", T::Loaded,  T::Wall,  T::Check,  run_raft_test},
        {"dive-test",      "", T::Loaded,  T::Wall,  T::Check,  run_dive_test},
        // Sponges on the sea floor, and the weed round them (engine/props/sea_beds.h).
        {"sponge-test",    "", T::Loaded,  T::Wall,  T::Check,  over<run_sponge_test>},
        {"wake-test",      "", T::Shown,   T::Wall,  T::Check,  run_wake_test},
        {"float-test",     "", T::Loaded,  T::Wall,  T::Check,  run_float_test},
        {"hair-test",      "", T::Shown,   T::Wall,  T::Check,  run_hair_test},
        {"move-sheet",     "", T::Shown,   T::Wall,  T::Report, run_move_sheet},
        {"pose-sheet",     "", T::Shown,   T::Wall,  T::Report, run_pose_sheet},
        {"walk",           "", T::Shown,   T::Wall,  T::Report, run_walk},
        {"flight",         "", T::Shown,   T::Wall,  T::Report, run_flight},
    };
    n = sizeof all / sizeof all[0];
    return all;
}

inline const TestRunDef* test_runs(size_t& n) {
    typedef TestDef T;
    static const TestRunDef all[] = {
        {"check-dialect", "check-dialect",  "--check-dialect",       "dialect_check.txt"},
        {"probe-field",   "probe-field",    "--probe-field",         "field_probe.txt"},
        // One computer, and 150 ms with 2% lost: eleven minutes each, so apart.
        {"join-test",     "join-test-0",    "--join-test 0",         "join_test.txt"},
        {"join-test",     "join-test-150",  "--join-test 150",       "join_test.txt"},
        // --shot's own checks.
        {"shot", "shot",             "--shot build/shot.bmp",                      "shot.bmp.txt"},
        {"shot", "shot-ambient",     "--shot build/shot.bmp --ambient-test",       "shot.bmp.ambient.txt",     "", "", T::Check},
        {"shot", "shot-translucent", "--shot build/shot.bmp --translucent-test",   "shot.bmp.translucent.txt", "", "", T::Check},
        {"shot", "shot-particles",   "--shot build/shot.bmp --particle-burst",     "shot.bmp.particles.txt",   "", "", T::Check},
        // A lamp hung by a wall at night, and taken away.
        {"shot", "shot-emitter",     "--shot build/shot.bmp --emitter-cycle --time 23 --cam 129 46.6 333 3.14159 -0.1 --put wood_wall_2x2 129 330",
                                                                                   "shot.bmp.emitter.txt",     "", "", T::Check},
        {"shot", "shot-mushroom",    "--shot build/shot.bmp --mushroom-test",      "mushroom_test.txt"},
        {"shot", "shot-adapt",       "--shot build/shot.bmp --dig-tunnel --adapt-test", "adapt_test.txt"},
        {"dig-save",      "dig-save",       "--dig-save",            "dig_save.txt"},
        {"dig-verify",    "dig-verify",     "--dig-verify",          "dig_verify.txt", "did NOT survive|save: NO|m: NO", "dig-save"},
        {"leak-test",     "leak-test",      "--leak-test",           "leak_report.txt", "FAIL|LEAKS|VOID"},
        {"overhang",      "overhang",       "--overhang",            "overhang.txt", "COLLISION FAILURE|not a pass"},
        {"swim",          "swim",           "--swim",                "swim.txt", "FAIL|NOT TESTED"},
        {"copy-test",     "copy-world",     "--copy-test world",     "copy_test.txt"},
        {"copy-test",     "copy-people",    "--copy-test people",    "people_test.txt"},
        {"hair-test",     "hair-phys",      "--hair-test phys",      "hair_test_phys.txt"},
        {"hair-test",     "hair-body",      "--hair-test body",      "hair_test_body.txt"},
        {"hair-test",     "hair-look",      "--hair-test look",      "hair_test_look.txt"},
        {"hair-test",     "hair-cost",      "--hair-test cost",      "hair_test_cost.txt", "", "", T::Alone},
        {"fell-save",     "fell-save",      "--fell-save",           "fell.txt"},
        {"fell-verify",   "fell-verify",    "--fell-verify",         "fell.txt", "", "fell-save"},
        {"poise-stills",  "poise-stills",   "--poise-stills satyr",  "poise_stills_satyr.txt"},
        {"pose-sheet",    "pose-sheet",     "--pose-sheet",          "pose_sheet.txt"},
        {"pose-sheet",    "pose-held",      "--pose-sheet --pose-held", "pose_sheet.txt", "", "", T::Check},
    };
    n = sizeof all / sizeof all[0];
    return all;
}

// --list-tests: every run, one to a line of JSON, on stdout. The server prints the same of its parts.
inline int list_tests() {
    static const char* const needs[] = {"nothing", "window", "opening", "device", "shown", "loaded"};
    static const char* const kinds[] = {"check", "alone", "report", "child"};
    size_t n = 0, m = 0;
    const TestDef* all = test_list(n);
    const TestRunDef* runs = test_runs(m);
    auto line = [&](const TestDef& t, const TestRunDef& r) {
        std::printf("{\"name\": \"%s\", \"args\": \"%s\", \"report\": \"%s\", \"said\": \"%s\", \"after\": \"%s\", "
                    "\"kind\": \"%s\", \"sections\": \"%s\", \"needs\": \"%s\", \"clock\": \"%s\"}\n",
                    r.name, r.args, r.report, r.said, r.after, kinds[r.kind < 0 ? int(t.kind) : r.kind], t.sections, needs[t.needs],
                    t.clock == TestDef::Fixed ? "fixed" : "wall");
    };
    size_t used = 0;
    for (size_t i = 0; i < n; ++i) {
        bool any = false;
        for (size_t k = 0; k < m; ++k) if (std::string(runs[k].test) == all[i].name) { line(all[i], runs[k]); any = true; ++used; }
        if (any) continue;
        std::string file = all[i].name;
        for (char& c : file) if (c == '-') c = '_';
        const std::string args = std::string("--") + all[i].name;
        file += ".txt";
        line(all[i], TestRunDef{all[i].name, all[i].name, args.c_str(), file.c_str()});
    }
    std::fflush(stdout);
    return used == m ? 0 : 1;      // a run of a test there is not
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
