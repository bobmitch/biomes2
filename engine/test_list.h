#pragma once
// THE TESTS, one list (docs/fastertests.md). A mode asked for by name on the command line:
//
//   engine.exe --<name> [...] [--only <section>[,<section>]]
//
// A row says what a runner has to know and the program itself uses. It grows as modes move out
// of main.cpp's own chain of flags; one that is not here yet still runs as it always has.
//
// Names are matched WHOLE: --fell is not found in --fell-chain, nor --only in --pose-only.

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

struct TestDef {
    // FIXED: every step is so much simulated time, so it may run as fast as it can and does not
    // wait for the display. WALL: it is timed by the clock, and presents as it always did.
    enum Clock { Fixed, Wall };
    // NONE: no window's device and no world of its own. DEVICE: both.
    enum Needs { None, Device };
    const char* name;
    const char* sections;      // what --only may ask for, spaces between; "" is a test in one piece
    Needs needs;
    Clock clock;
};

inline const TestDef* test_list(size_t& n) {
    static const TestDef all[] = {
        {"join-test",   "door plays fights company sails logs story forages returns", TestDef::None, TestDef::Wall},
        {"server-test", "", TestDef::None,   TestDef::Wall},
        {"build-test",  "", TestDef::Device, TestDef::Fixed},
        {"dig-settle",  "", TestDef::Device, TestDef::Fixed},
        {"dig-water",   "", TestDef::Device, TestDef::Fixed},
        {"fell",        "", TestDef::Device, TestDef::Fixed},
        {"fell-save",   "", TestDef::Device, TestDef::Fixed},
        {"fell-verify", "", TestDef::Device, TestDef::Fixed},
        {"fell-chain",  "", TestDef::Device, TestDef::Fixed},
    };
    n = sizeof all / sizeof all[0];
    return all;
}

// The words of a command line, or of any list with `sep` between.
inline std::vector<std::string> test_words(const std::string& s, char sep = ' ') {
    std::vector<std::string> v;
    std::string w;
    for (char c : s + sep) {
        if (c != sep) w += c;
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
