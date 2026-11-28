// ---------------------------------------------------------------------------
// `engine.exe --particle-test` (ADR-008 phase 2).
//
// Section A is the table's own rules, on a table this file writes, so
// retuning game/data/particles.json moves nothing here -- the trick
// --survival-test uses, and for the same reason: a test that reads the
// shipping data tests the data, not the code. It covers what a row means,
// that the closed vocabulary COMPOSES (a kind using every module at once,
// added by writing JSON and no C++, which is decision 3's whole claim),
// and that every way of writing a bad row is refused with an error that
// names the row.
//
// Section B loads the shipping table and prints it, so a change to the
// data shows up in the report without failing the test.
// ---------------------------------------------------------------------------
#include "engine/particles/particle_test.h"

#include "engine/particles/particle_table.h"

#include <cstdio>
#include <string>
#include <vector>

namespace engine {
namespace {

using namespace engine::particles;

bool write_file(const char* path, const std::string& text) {
    FILE* f = std::fopen(path, "w");
    if (!f) return false;
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
    return true;
}

// A table using every module in the vocabulary at once. If this loads,
// a new effect really is a row and no C++.
const char* kGoodTable = R"JSON({
  "budget": { "total": 12000 },
  "kinds": [
    {
      "id": "test_chip",
      "layer": "ballistic",
      "draw": "cutout",
      "size_m": [0.01, 0.04],
      "colour": [255, 128, 0],
      "life_s": [2.0, 4.0],
      "emit": { "shape": "cone", "half_angle_deg": 30,
                "speed": [2.0, 5.0], "count": [6, 12] },
      "forces": ["gravity", "drag", "wind"],
      "drag": 1.5,
      "collide": "bounce",
      "restitution": 0.25,
      "friction": 0.6,
      "on_hit": { "kind": "test_puff", "chance": 0.3 },
      "budget": 2000
    },
    {
      "id": "test_puff",
      "layer": "ballistic",
      "draw": "additive",
      "size_m": 0.2,
      "life_s": 1.0,
      "emit": { "shape": "sphere", "speed": 0.5, "count": 3 },
      "forces": ["buoyancy"],
      "buoyancy": 0.4,
      "collide": "none",
      "budget": 500
    },
    {
      "id": "test_ember",
      "layer": "ballistic",
      "draw": "additive",
      "size_m": [0.01, 0.02],
      "colour": [255, 180, 60],
      "life_s": [1.0, 2.0],
      "emit": { "shape": "disc", "half_angle_deg": 12,
                "speed": [0.5, 2.0], "count": [1, 3] },
      "forces": ["gravity", "drag", "wind", "buoyancy"],
      "drag": 2.0,
      "buoyancy": 1.2,
      "collide": "die",
      "on_hit": { "kind": "test_puff", "chance": 1.0 },
      "light": { "mode": "group", "lumens": 2.0, "range_m": 3.0,
                 "max_lights": 1, "lumens_max": 40.0 },
      "budget": 400
    }
  ]
})JSON";

struct Bad { const char* why; const char* json; const char* expect; };

const Bad kBad[] = {
    {"a duplicate id", R"({"kinds":[
        {"id":"a","collide":"none"},{"id":"a","collide":"none"}]})", "twice"},
    {"an unknown layer", R"({"kinds":[{"id":"a","layer":"fog"}]})", "ballistic, ambient or medium"},
    {"an ambient row, which is phase 4", R"({"kinds":[{"id":"a","layer":"ambient"}]})", "not built yet"},
    {"a medium row, which is phases 6-7", R"({"kinds":[{"id":"a","layer":"medium"}]})", "not built yet"},
    {"an unknown draw mode", R"({"kinds":[{"id":"a","draw":"blend"}]})", "cutout or additive"},
    {"an unknown emit shape", R"({"kinds":[{"id":"a","emit":{"shape":"ring"}}]})", "point, cone, sphere or disc"},
    {"an unknown force", R"({"kinds":[{"id":"a","forces":["magnetism"]}]})", "gravity, drag, wind or buoyancy"},
    {"an unknown collide", R"({"kinds":[{"id":"a","collide":"splat"}]})", "none, bounce, stick or die"},
    {"a backwards range", R"({"kinds":[{"id":"a","life_s":[4,1]}]})", "hi is below lo"},
    {"a zero lifetime", R"({"kinds":[{"id":"a","life_s":0}]})", "life_s must be above 0"},
    {"a colour out of range", R"({"kinds":[{"id":"a","colour":[300,0,0]}]})", "sRGB 0-255"},
    {"a colour of the wrong length", R"({"kinds":[{"id":"a","colour":[1,2]}]})", "[r, g, b]"},
    {"restitution over 1", R"({"kinds":[{"id":"a","collide":"bounce","restitution":1.5}]})", "restitution is 0 to 1"},
    {"on_hit naming no kind", R"({"kinds":[
        {"id":"a","collide":"bounce","on_hit":{"kind":"ghost"}}]})", "names no kind"},
    {"on_hit naming itself", R"({"kinds":[
        {"id":"a","collide":"bounce","on_hit":{"kind":"a"}}]})", "names itself"},
    {"on_hit with no collision to hang on", R"({"kinds":[
        {"id":"a","collide":"none","on_hit":{"kind":"a"}}]})", "needs a collide"},
    {"a budget over the global cap", R"({"budget":{"total":100},
        "kinds":[{"id":"a","budget":500}]})", "over the global"},
    {"a light with no lumens", R"({"kinds":[
        {"id":"a","light":{"mode":"group","range_m":3}}]})", "must be above 0"},
    {"a light whose ceiling is below one particle", R"({"kinds":[
        {"id":"a","light":{"mode":"each","lumens":10,"range_m":3,"lumens_max":2}}]})", "below one particle"},
    {"an empty table", R"({"kinds":[]})", "no kinds"},
};

}  // namespace

int run_particle_test(const char* path) {
    FILE* f = std::fopen(path, "w");
#define REPORT(...) do { if (f) std::fprintf(f, __VA_ARGS__); } while (0)
    REPORT("--particle-test: the particle table (ADR-008 phase 2)\n\n");
    int failures = 0;
    auto check = [&](bool ok, const char* what) {
        if (!ok) { ++failures; REPORT("  FAIL %s\n", what); }
        return ok;
    };

    // --- A: the rules, on a table this test writes --------------------------
    REPORT("--- A: a table of its own, so the shipping data cannot move this ---\n\n");
    const char* good_path = "build/particle_test_table.json";
    if (!write_file(good_path, kGoodTable)) {
        REPORT("FAILED: could not write %s\n", good_path);
        if (f) std::fclose(f);
        return 1;
    }

    ParticleTable t;
    std::string error;
    if (!t.load(good_path, error)) {
        REPORT("FAILED to load the test table: %s\n", error.c_str());
        if (f) std::fclose(f);
        return 1;
    }
    REPORT("loaded %zu kinds, global budget %d\n\n", t.kinds.size(), t.total_budget);
    check(t.kinds.size() == 3, "three kinds");
    check(t.total_budget == 12000, "the global budget is read");

    const int chip = t.find("test_chip");
    const int puff = t.find("test_puff");
    const int ember = t.find("test_ember");
    if (check(chip >= 0 && puff >= 0 && ember >= 0, "every kind is found by id")) {
        const ParticleKind& c = t.kinds[size_t(chip)];
        check(c.layer == Layer::Ballistic, "chip: layer");
        check(c.draw == Draw::Cutout, "chip: draw");
        check(c.size_m.lo == 0.01f && c.size_m.hi == 0.04f, "chip: size range");
        check(c.life_s.lo == 2.0f && c.life_s.hi == 4.0f, "chip: life range");
        check(c.emit.shape == EmitShape::Cone, "chip: emit shape");
        check(c.emit.count.lo == 6.0f && c.emit.count.hi == 12.0f, "chip: emit count");
        check(c.gravity && c.drag_on && c.wind && !c.buoyant, "chip: the three forces it asked for");
        check(c.collide == Collide::Bounce, "chip: collide");
        check(c.restitution == 0.25f && c.friction == 0.6f, "chip: bounce numbers");
        check(c.on_hit.kind == puff, "chip: on_hit resolves to the puff");
        check(c.on_hit.chance == 0.3f, "chip: on_hit chance");
        check(c.budget == 2000, "chip: budget");
        check(c.light.mode == LightMode::None, "chip: no light by default");
        // sRGB 255,128,0 linearised: 1, ~0.2158, 0.
        check(c.colour[0] > 0.999f && c.colour[0] < 1.001f, "chip: red linearises to 1");
        check(c.colour[1] > 0.21f && c.colour[1] < 0.22f, "chip: green linearises off the sRGB curve");
        check(c.colour[2] == 0.0f, "chip: blue stays 0");

        const ParticleKind& p = t.kinds[size_t(puff)];
        check(p.draw == Draw::Additive, "puff: additive");
        check(p.size_m.lo == 0.2f && p.size_m.hi == 0.2f, "puff: one number is a degenerate range");
        check(p.emit.count.lo == 3.0f && p.emit.count.hi == 3.0f, "puff: so is its count");
        check(p.buoyant && !p.gravity, "puff: buoyancy alone");
        check(p.on_hit.kind < 0, "puff: no on_hit");

        const ParticleKind& em = t.kinds[size_t(ember)];
        check(em.gravity && em.drag_on && em.wind && em.buoyant, "ember: all four forces compose");
        check(em.collide == Collide::Die, "ember: collide die");
        check(em.emit.shape == EmitShape::Disc, "ember: disc emitter");
        check(em.on_hit.kind == puff, "ember: a second kind may name the same target");
        check(em.light.mode == LightMode::Group, "ember: a group light (decision 7)");
        check(em.light.lumens == 2.0f && em.light.range_m == 3.0f, "ember: its light numbers");
        check(em.light.lumens_max == 40.0f, "ember: its lumens ceiling");
    }
    REPORT("  a kind using every module at once loaded with no C++ change,\n"
           "  which is decision 3's claim: a new effect is a row.\n\n");

    // --- the ways a row can be wrong ---------------------------------------
    REPORT("--- every bad row is refused, with an error naming it ---\n\n");
    const char* bad_path = "build/particle_test_bad.json";
    for (const Bad& b : kBad) {
        if (!write_file(bad_path, b.json)) { ++failures; continue; }
        ParticleTable bt;
        std::string be;
        const bool loaded = bt.load(bad_path, be);
        if (loaded) {
            ++failures;
            REPORT("  FAIL %-44s was ACCEPTED\n", b.why);
            continue;
        }
        if (be.find(b.expect) == std::string::npos) {
            ++failures;
            REPORT("  FAIL %-44s refused, but the error did not say '%s':\n        %s\n",
                   b.why, b.expect, be.c_str());
            continue;
        }
        REPORT("  ok   %-44s %s\n", b.why, be.c_str());
    }

    // A refused table must leave the old one untouched: a designer who
    // saves a typo should keep playing with what was loaded before.
    {
        ParticleTable keep;
        std::string e2;
        keep.load(good_path, e2);
        const size_t before = keep.kinds.size();
        write_file(bad_path, R"({"kinds":[{"id":"a","layer":"fog"}]})");
        const bool ok = keep.load(bad_path, e2);
        REPORT("\n");
        check(!ok, "a bad table is refused");
        check(keep.kinds.size() == before, "...and leaves the table that was loaded alone");
    }

    // --- B: the shipping table ---------------------------------------------
    REPORT("\n--- B: game/data/particles.json as it ships ---\n\n");
    ParticleTable ship;
    std::string se;
    if (!ship.load("game/data/particles.json", se)) {
        ++failures;
        REPORT("  FAIL the shipping table did not load: %s\n", se.c_str());
    } else {
        REPORT("global budget %d over %zu kinds\n\n", ship.total_budget, ship.kinds.size());
        REPORT("%-12s %-10s %-9s %-13s %-22s %7s %-10s\n",
               "id", "layer", "draw", "life s", "forces", "budget", "on_hit");
        int sum = 0;
        for (const ParticleKind& k : ship.kinds) {
            char forces[64];
            std::snprintf(forces, sizeof forces, "%s%s%s%s",
                          k.gravity ? "gravity " : "", k.drag_on ? "drag " : "",
                          k.wind ? "wind " : "", k.buoyant ? "buoyancy" : "");
            char life[16];
            std::snprintf(life, sizeof life, "%.1f-%.1f", k.life_s.lo, k.life_s.hi);
            REPORT("%-12s %-10s %-9s %-13s %-22s %7d %-10s\n",
                   k.id.c_str(), layer_name(k.layer), draw_name(k.draw), life, forces,
                   k.budget, k.on_hit.kind >= 0 ? ship.kinds[size_t(k.on_hit.kind)].id.c_str() : "-");
            sum += k.budget;
        }
        REPORT("\nper-kind budgets sum to %d of the global %d\n", sum, ship.total_budget);
        check(sum <= ship.total_budget,
              "the per-kind budgets fit inside the global cap");
    }

    REPORT("\nfailures: %d\n", failures);
    REPORT("\nNot covered yet: nothing SIMULATES or DRAWS a particle. This is\n"
           "the table and its rules; the GPU buffers, the spawn ring, the\n"
           "integrate pass and the draw are the rest of phase 2.\n");
    if (f) std::fclose(f);
    return failures;
}

}  // namespace engine
