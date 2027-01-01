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
//
// Section C runs the simulation on a world of known shape, and section D
// the light groups over it (ADR-008 decision 7): the GPU's reduction
// against the CPU's own mean over the same pool, which is the one check
// worth making about a readback -- two independent sums agreeing.
// ---------------------------------------------------------------------------
#include "engine/particles/particle_test.h"

#include "engine/particles/particle_table.h"
#include "engine/particles/particles.h"
#include "engine/particles/smoke.h"
#include "engine/particles/test_device.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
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
      "id": "test_motes",
      "layer": "ambient",
      "draw": "cutout",
      "size_m": [0.004, 0.009],
      "colour": [230, 220, 160],
      "ambient": {
        "count": 1500,
        "box_m": [30, 14, 30],
        "fall_m_s": 0.2,
        "drift": 0.4,
        "sway_m": 0.3,
        "altitude_m": [0, 400],
        "hours": [6, 20],
        "rain_max": 0.3
      }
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


// A table for section C: three kinds whose behaviour is arithmetic anyone
// can check by hand, rather than the shipping ones whose numbers are
// chosen to look right.
const char* kSimTable = R"JSON({
  "budget": { "total": 200 },
  "kinds": [
    { "id": "faller", "life_s": 100, "size_m": 0.05,
      "emit": { "shape": "point", "speed": 0, "count": 8 },
      "forces": ["gravity"],
      "collide": "bounce", "restitution": 0.0, "friction": 1.0, "budget": 32 },
    { "id": "brief", "life_s": 0.5, "size_m": 0.05,
      "emit": { "shape": "point", "speed": 0, "count": 4 },
      "collide": "none", "budget": 16 },
    { "id": "blown", "life_s": 100, "size_m": 0.05,
      "emit": { "shape": "point", "speed": 0, "count": 4 },
      "forces": ["wind", "drag"], "drag": 10.0,
      "collide": "none", "budget": 16 },
    { "id": "lamp", "life_s": 100, "size_m": 0.05,
      "emit": { "shape": "point", "speed": 0, "count": 6 },
      "collide": "none",
      "light": { "mode": "group", "lumens": 2.0, "range_m": 5.0,
                 "max_lights": 2, "lumens_max": 30.0 },
      "budget": 64 },
    { "id": "lamp_each", "life_s": 100, "size_m": 0.05,
      "emit": { "shape": "point", "speed": 0, "count": 3 },
      "collide": "none",
      "light": { "mode": "each", "lumens": 4.0, "range_m": 3.0,
                 "max_lights": 2, "lumens_max": 8.0 },
      "budget": 16 }
  ]
})JSON";

// A world of exactly known shape: 32 x 32 x 32 of 1 m, solid up to and
// including y = 7, air above. The top surface is therefore 8. Synthetic
// rather than the real near field on purpose -- a test that has to find a
// flat piece of ground first is testing the world, not the simulation.
const int kSimDim = 32;
const float kSimFloorTop = 8.0f;

// Section D's emitters, well inside the world and well apart: A and B are
// ten metres from each other, far past the two-metre radius a burst joins
// an existing group within, so they must land in groups of their own.
const float kLampA[3] = {6.0f, 20.0f, 6.0f};
const float kLampB[3] = {16.0f, 20.0f, 6.0f};
const float kLampC[3] = {6.0f, 20.0f, 16.0f};

bool make_world(engine::testgpu::Device& g,
                Microsoft::WRL::ComPtr<ID3D12Resource>& occ,
                Microsoft::WRL::ComPtr<ID3D12Resource>& top,
                Microsoft::WRL::ComPtr<ID3D12Resource>& upload_occ,
                Microsoft::WRL::ComPtr<ID3D12Resource>& upload_top,
                ID3D12DescriptorHeap* heap) {
    D3D12_HEAP_PROPERTIES def = {};
    def.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC od = {};
    od.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
    od.Width = UINT(kSimDim); od.Height = UINT(kSimDim); od.DepthOrArraySize = UINT16(kSimDim);
    od.MipLevels = 1; od.Format = DXGI_FORMAT_R32_FLOAT; od.SampleDesc.Count = 1;
    if (FAILED(g.device->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &od,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&occ)))) return false;

    D3D12_RESOURCE_DESC td = od;
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.DepthOrArraySize = 1;
    if (FAILED(g.device->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &td,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&top)))) return false;

    auto fill = [&](ID3D12Resource* dst, const D3D12_RESOURCE_DESC& desc,
                    Microsoft::WRL::ComPtr<ID3D12Resource>& up, bool is_occ) {
        UINT rows = 0; UINT64 row_bytes = 0, total = 0;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp = {};
        g.device->GetCopyableFootprints(&desc, 0, 1, 0, &fp, &rows, &row_bytes, &total);
        if (!g.buffer(up, size_t(total), D3D12_HEAP_TYPE_UPLOAD, false,
                      D3D12_RESOURCE_STATE_GENERIC_READ)) return false;
        unsigned char* p = nullptr;
        D3D12_RANGE none = {0, 0};
        if (FAILED(up->Map(0, &none, reinterpret_cast<void**>(&p)))) return false;
        const UINT slices = is_occ ? UINT(kSimDim) : 1u;
        for (UINT z = 0; z < slices; ++z)
            for (UINT y = 0; y < rows; ++y) {
                float* row = reinterpret_cast<float*>(
                    p + fp.Offset + (size_t(z) * rows + y) * fp.Footprint.RowPitch);
                for (int x = 0; x < kSimDim; ++x) {
                    // Texture3D is indexed (x, y, z); the slice index IS y
                    // for an occupancy volume laid out as the near field's.
                    row[x] = is_occ ? (int(y) <= 7 ? 1.0f : 0.0f) : kSimFloorTop;
                }
            }
        up->Unmap(0, nullptr);
        D3D12_TEXTURE_COPY_LOCATION d = {}, s = {};
        d.pResource = dst; d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; d.SubresourceIndex = 0;
        s.pResource = up.Get(); s.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; s.PlacedFootprint = fp;
        g.cmd->CopyTextureRegion(&d, 0, 0, 0, &s, nullptr);
        return true;
    };

    g.begin();
    if (!fill(occ.Get(), od, upload_occ, true)) return false;
    if (!fill(top.Get(), td, upload_top, false)) return false;
    D3D12_RESOURCE_BARRIER b[2] = {};
    for (int i = 0; i < 2; ++i) {
        b[i].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b[i].Transition.pResource = i == 0 ? occ.Get() : top.Get();
        b[i].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b[i].Transition.StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        b[i].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    }
    g.cmd->ResourceBarrier(2, b);
    g.submit();

    const UINT inc = g.device->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart();
    D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sd.Format = DXGI_FORMAT_R32_FLOAT;
    sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
    sd.Texture3D.MipLevels = 1;
    g.device->CreateShaderResourceView(occ.Get(), &sd, h);
    h.ptr += inc;
    sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    g.device->CreateShaderResourceView(top.Get(), &sd, h);
    return true;
}

struct Bad { const char* why; const char* json; const char* expect; };

const Bad kBad[] = {
    {"a duplicate id", R"({"kinds":[
        {"id":"a","collide":"none"},{"id":"a","collide":"none"}]})", "twice"},
    {"an unknown layer", R"({"kinds":[{"id":"a","layer":"fog"}]})", "ballistic, ambient or medium"},
    {"an ambient row with no ambient block", R"({"kinds":[{"id":"a","layer":"ambient"}]})",
        "needs an `ambient` block"},
    {"an ambient row that wants to collide", R"({"kinds":[
        {"id":"a","layer":"ambient","collide":"bounce","ambient":{"count":10}}]})", "cannot collide"},
    {"an ambient row that wants forces", R"({"kinds":[
        {"id":"a","layer":"ambient","forces":["gravity"],"ambient":{"count":10}}]})", "takes no forces"},
    {"an ambient row that wants a budget", R"({"kinds":[
        {"id":"a","layer":"ambient","budget":10,"ambient":{"count":10}}]})", "owns no pool slots"},
    {"an ambient block on a ballistic row", R"({"kinds":[
        {"id":"a","ambient":{"count":10}}]})", "needs layer 'ambient'"},
    {"a medium row, which is phases 6-7", R"({"kinds":[{"id":"a","layer":"medium"}]})", "not built yet"},
    {"an unknown draw mode", R"({"kinds":[{"id":"a","draw":"blend"}]})",
     "cutout, additive, cloud, flame, translucent, glint or spray"},
    {"an unknown emit shape", R"({"kinds":[{"id":"a","emit":{"shape":"ring"}}]})", "point, cone, sphere or disc"},
    {"an unknown force", R"({"kinds":[{"id":"a","forces":["magnetism"]}]})", "gravity, drag, wind, buoyancy or flutter"},
    {"an unknown collide", R"({"kinds":[{"id":"a","collide":"splat"}]})", "none, bounce, stick or die"},
    {"a negative emitter radius", R"({"kinds":[{"id":"a","emit":{"radius_m":-1}}]})",
     "emit.radius_m must not be negative"},
    {"an unknown cut", R"({"kinds":[{"id":"a","cut":"star"}]})", "disc, triangle or drop"},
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
    check(t.kinds.size() == 4, "four kinds, one of them a whole other LAYER");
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
        REPORT("%-12s %-10s %-9s %-13s %-22s %7s %-10s\n\n", "", "", "", "(ambient:", "its motion)",
               "count", "");
        int sum = 0;
        for (const ParticleKind& k : ship.kinds) {
            char forces[64];
            std::snprintf(forces, sizeof forces, "%s%s%s%s",
                          k.gravity ? "gravity " : "", k.drag_on ? "drag " : "",
                          k.wind ? "wind " : "", k.buoyant ? "buoyancy" : "");
            char life[16];
            std::snprintf(life, sizeof life, "%.1f-%.1f", k.life_s.lo, k.life_s.hi);
            // An AMBIENT row has neither a lifetime nor a pool slice: what
            // it has is a count, which is what goes in that column.
            const bool amb = k.layer == Layer::Ambient;
            if (amb) {
                std::snprintf(forces, sizeof forces, "fall %.2f drift %.2f", k.ambient.fall_m_s,
                              k.ambient.drift);
                std::snprintf(life, sizeof life, "-");
            }
            REPORT("%-12s %-10s %-9s %-13s %-22s %7d %-10s\n",
                   k.id.c_str(), layer_name(k.layer), draw_name(k.draw), life, forces,
                   amb ? k.ambient.count : k.budget,
                   k.on_hit.kind >= 0 ? ship.kinds[size_t(k.on_hit.kind)].id.c_str() : "-");
            sum += k.budget;
        }
        REPORT("\nper-kind budgets sum to %d of the global %d\n", sum, ship.total_budget);
        check(sum <= ship.total_budget,
              "the per-kind budgets fit inside the global cap");
    }


    // --- B2: smoke keeps what it knows about each element with THAT element --
    // A room at x < 0 (a built roof over everything in it) and the open at x > 0.
    // An element looks round on its first step, before it asks for the wind, so
    // the wind is never asked for in the room and always in the open -- unless
    // what was found out about one element is read for another.
    {
        SmokeField::Env env;
        int in_room = 0, in_open = 0;
        env.piece_blocked = [](const float from[3], const float[3]) { return from[0] < 0.0f; };
        env.wind = [&](float x, float, float, float out[3]) {
            ++(x < 0.0f ? in_room : in_open);
            out[0] = out[1] = out[2] = 0.0f;
        };
        ParticleKind row;
        row.size_m = {1.0f, 1.0f};
        row.emit.speed = {0.0f, 0.0f};
        const float room[3] = {-5.0f, 0.0f, 0.0f}, open[3] = {5.0f, 0.0f, 0.0f};
        // Steps with a puff each, every `nth` in the open and the rest in the room;
        // how often the wind was asked for wrongly, either way.
        auto wrong = [&](SmokeField& field, int steps, int nth) {
            int bad = 0;
            for (int i = 0; i < steps; ++i) {
                field.emit(i % nth ? room : open, 0.1f, 1.0f, 1, unsigned(i) * 7919u);
                in_room = in_open = 0;
                field.step(1.0f / 60.0f, env);
                int open_n = 0;
                for (const SmokeField::Element& e : field.elements()) open_n += e.pos[0] > 0.0f;
                bad += in_room + std::abs(in_open - open_n);
            }
            return bad;
        };
        SmokeField over_f, clear_f, die_f;
        row.life_s = {100.0f, 100.0f};
        row.budget = 8;
        over_f.configure(0, row, 0, 0);
        const int over = wrong(over_f, 200, 3);
        const bool full = over_f.size() == 8;
        clear_f.configure(0, row, 0, 0);
        wrong(clear_f, 6, 1000);      // in the room, all but the first
        clear_f.clear();
        const int cleared = wrong(clear_f, 6, 1);   // and then all in the open
        row.life_s = {0.05f, 0.6f};
        row.budget = 400;
        die_f.configure(0, row, 0, 0);
        const int dying = wrong(die_f, 300, 3);
        REPORT("\nsmoke   wind asked for wrongly: %d over the budget, %d after a clear, %d as they die\n",
               over, cleared, dying);
        check(full, "smoke: the budget holds");
        check(over == 0, "smoke: over its budget, each element keeps its own roof");
        check(cleared == 0, "smoke: after a clear, nothing of the last ones is left");
        check(dying == 0, "smoke: as elements die, each keeps its own roof");
    }

    // --- C: spawn and integrate, on the GPU --------------------------------
    REPORT("\n--- C: the simulation, on a world of known shape ---\n\n");
    REPORT("a 32 m cube, solid to y = 7, so the top surface is y = %.0f.\n\n", kSimFloorTop);
    {
        const char* sim_path = "build/particle_test_sim.json";
        ParticleTable st;
        std::string e3;
        if (!write_file(sim_path, kSimTable) || !st.load(sim_path, e3)) {
            ++failures;
            REPORT("  FAIL the simulation table did not load: %s\n", e3.c_str());
        } else {
            testgpu::Device g;
            std::string ge;
            if (!g.init(ge)) {
                ++failures;
                REPORT("  FAIL no device: %s\n", ge.c_str());
            } else {
                Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap;
                D3D12_DESCRIPTOR_HEAP_DESC hd = {};
                hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
                hd.NumDescriptors = 2;
                hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
                Microsoft::WRL::ComPtr<ID3D12Resource> occ, top, up_occ, up_top;
                Particles sim;
                std::string pe;
                if (FAILED(g.device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap))) ||
                    !make_world(g, occ, top, up_occ, up_top, heap.Get())) {
                    ++failures;
                    REPORT("  FAIL could not build the test world\n");
                } else if (!sim.init(g.device.Get(), st, nullptr, pe)) {
                    ++failures;
                    REPORT("  FAIL Particles::init: %s\n", pe.c_str());
                } else {
                    const int faller = st.find("faller");
                    const int brief = st.find("brief");
                    const int blown = st.find("blown");
                    REPORT("pool %u slots over %zu kinds\n", sim.pool_size(), st.kinds.size());

                    const float at[3] = {16.0f, 20.0f, 16.0f};
                    const float up[3] = {0.0f, 1.0f, 0.0f};
                    const int nf = sim.emit(faller, at, up);
                    const int nb = sim.emit(brief, at, up);
                    const int nw = sim.emit(blown, at, up);
                    check(nf == 8 && nb == 4 && nw == 4, "each burst spawns its count");

                    // Section D's subjects (decision 7). `lamp` has no
                    // forces and leaves at speed 0, so every particle
                    // stays exactly where it was emitted and the centroid
                    // the GPU reduces to is a number anyone can predict.
                    // ONE burst at A, THREE at B ten metres away: two
                    // emitters, so two groups, and the second is over the
                    // row's lumens ceiling where the first is under it.
                    const int lamp = st.find("lamp");
                    const int lamp_each = st.find("lamp_each");
                    const float lamp_a[3] = {kLampA[0], kLampA[1], kLampA[2]};
                    const float lamp_b[3] = {kLampB[0], kLampB[1], kLampB[2]};
                    const float lamp_c[3] = {kLampC[0], kLampC[1], kLampC[2]};
                    sim.emit(lamp, lamp_a, up);
                    for (int i = 0; i < 3; ++i) sim.emit(lamp, lamp_b, up);
                    sim.emit(lamp_each, lamp_c, up);

                    Particles::Frame fr;
                    fr.dt = 1.0f / 60.0f;
                    fr.wind_dir[0] = 1.0f; fr.wind_dir[1] = 0.0f;
                    fr.wind_speed = 10.0f;
                    fr.gust = 0.0f;          // no gust: the wind is exactly 10 m/s along +x
                    fr.bound = 1;
                    fr.nf_dims[0] = kSimDim;
                    fr.nf_dims[1] = kSimDim;
                    fr.nf_dims[2] = kSimDim;

                    ID3D12DescriptorHeap* heaps[] = {heap.Get()};
                    g.begin();
                    g.cmd->SetDescriptorHeaps(1, heaps);
                    const D3D12_GPU_DESCRIPTOR_HANDLE world =
                        heap->GetGPUDescriptorHandleForHeapStart();
                    for (int step = 0; step < 120; ++step) {   // two seconds
                        fr.time = float(step) * fr.dt;
                        sim.record(g.cmd.Get(), fr, world);
                    }
                    sim.record_readback(g.cmd.Get());
                    g.submit();

                    const Particles::Readback* pool = sim.map_readback();
                    if (!pool) {
                        ++failures;
                        REPORT("  FAIL could not map the pool (device removed 0x%08lx)\n",
                               (unsigned long)g.device->GetDeviceRemovedReason());
                    } else {
                        auto slice = [&](int kind, int& alive, float mean[3], float& vy) {
                            alive = 0; vy = 0.0f;
                            mean[0] = mean[1] = mean[2] = 0.0f;
                            const int b = sim.slice_begin(kind), n = sim.slice_ring(kind);
                            for (int i = b; i < b + n; ++i) {
                                if (pool[i].life <= 0.0f) continue;
                                ++alive;
                                for (int c = 0; c < 3; ++c) mean[c] += pool[i].pos[c];
                                vy += pool[i].vel[1];
                            }
                            if (alive) {
                                for (int c = 0; c < 3; ++c) mean[c] /= float(alive);
                                vy /= float(alive);
                            }
                        };
                        int a; float m[3], vy;

                        slice(faller, a, m, vy);
                        REPORT("faller  %d alive, mean (%.2f, %.2f, %.2f), mean vel.y %.3f\n",
                               a, m[0], m[1], m[2], vy);
                        check(a == 8, "faller: all eight survive (its life is 100 s)");
                        check(m[1] > 7.0f && m[1] < 9.5f,
                              "faller: it fell 12 m and is resting on the floor at y = 8");
                        check(vy > -1.5f && vy < 1.5f,
                              "faller: restitution 0 and friction 1, so it is not bouncing");
                        check(m[0] > 15.5f && m[0] < 16.5f,
                              "faller: no wind force on it, so it fell straight down");

                        slice(brief, a, m, vy);
                        REPORT("brief   %d alive\n", a);
                        check(a == 0, "brief: a 0.5 s life is over after 2 s");

                        slice(blown, a, m, vy);
                        REPORT("blown   %d alive, mean (%.2f, %.2f, %.2f)\n",
                               a, m[0], m[1], m[2]);
                        check(a == 4, "blown: all four survive");
                        check(m[0] > 24.0f,
                              "blown: drag 10 carries it downwind at about the wind's 10 m/s");
                        check(m[1] > 19.5f && m[1] < 20.5f,
                              "blown: no gravity on it, so it held its height");
                        check(m[2] > 15.5f && m[2] < 16.5f,
                              "blown: and it went downwind only, which is +x");

                        // --- D: the light groups (decision 7) -----------
                        //
                        // What is checked is the thing the CPU cannot see
                        // for itself: the GPU's reduction. Its centroid is
                        // compared against the CPU's OWN mean over the same
                        // pool, grouped by the index it reads out of each
                        // particle's kind word -- two independent sums of
                        // the same particles, which is the only kind of
                        // agreement worth asserting about a readback.
                        REPORT("\n--- D: the light groups (decision 7) ---\n\n");
                        sim.read_groups(0);
                        const std::vector<Particles::GroupLight>& gl = sim.groups();
                        const int gl_first = sim.first_group(lamp);
                        const int ge_first = sim.first_group(lamp_each);
                        check(gl.size() == 4, "four group slots: lamp's two and lamp_each's two");

                        // The CPU's own mean, per group, off the readback.
                        float cpu[2][3] = {};
                        int cpu_n[2] = {0, 0};
                        {
                            const int b = sim.slice_begin(lamp), n = sim.slice_ring(lamp);
                            for (int i = b; i < b + n; ++i) {
                                if (pool[i].life <= 0.0f) continue;
                                const int g = int((pool[i].kind >> 19) & 7u);
                                if (g < 0 || g > 1) continue;
                                for (int c = 0; c < 3; ++c) cpu[g][c] += pool[i].pos[c];
                                ++cpu_n[g];
                            }
                            for (int g = 0; g < 2; ++g)
                                if (cpu_n[g])
                                    for (int c = 0; c < 3; ++c) cpu[g][c] /= float(cpu_n[g]);
                        }
                        if (gl.size() == 4) {
                            for (int g = 0; g < 2; ++g) {
                                const Particles::GroupLight& e = gl[size_t(gl_first + g)];
                                const float* want = g == 0 ? kLampA : kLampB;
                                const float d = std::sqrt(
                                    (e.centre[0] - cpu[g][0]) * (e.centre[0] - cpu[g][0]) +
                                    (e.centre[1] - cpu[g][1]) * (e.centre[1] - cpu[g][1]) +
                                    (e.centre[2] - cpu[g][2]) * (e.centre[2] - cpu[g][2]));
                                REPORT("lamp group %d: %.0f alive at (%.2f, %.2f, %.2f); the CPU's own "
                                       "mean over %d is %.4f m away\n",
                                       g, e.alive, e.centre[0], e.centre[1], e.centre[2], cpu_n[g], d);
                                check(int(e.alive + 0.5f) == cpu_n[g],
                                      "the GPU and the CPU count the same live particles");
                                check(d < 0.01f, "...and put their centroid in the same place");
                                const float dw = std::sqrt(
                                    (e.centre[0] - want[0]) * (e.centre[0] - want[0]) +
                                    (e.centre[2] - want[2]) * (e.centre[2] - want[2]));
                                check(dw < 0.01f, "...which is where the burst was emitted");
                            }
                            check(int(gl[size_t(gl_first)].alive + 0.5f) == 6 &&
                                      int(gl[size_t(gl_first + 1)].alive + 0.5f) == 18,
                                  "one burst went to A and three to B: a group is an EMITTER");
                            check(int(gl[size_t(ge_first)].alive + 0.5f) == 1 &&
                                      int(gl[size_t(ge_first + 1)].alive + 0.5f) == 1,
                                  "'each': one entry per particle, capped at max_lights");
                        }

                        // ...and what the renderer is handed. The lumens
                        // are the row's per-particle figure summed and
                        // capped: A's six are under its ceiling, B's
                        // eighteen are over it, which is the ceiling
                        // decision 7 makes every lighting row declare.
                        std::vector<LocalLight> out;
                        sim.lights(out);
                        REPORT("\n%zu local lights:", out.size());
                        for (size_t i = 0; i < out.size(); ++i)
                            REPORT(" [%08x %.1f lm at (%.1f, %.1f, %.1f)]", out[i].id, out[i].lumens,
                                   out[i].pos[0], out[i].pos[1], out[i].pos[2]);
                        REPORT("\n");
                        check(out.size() == 4, "four lights: two groups and two of 'each'");
                        if (out.size() == 4) {
                            check(std::fabs(out[0].lumens - 12.0f) < 0.01f,
                                  "A: six particles at 2 lm each, under the ceiling");
                            check(std::fabs(out[1].lumens - 30.0f) < 0.01f,
                                  "B: eighteen would be 36, held at the row's lumens_max of 30");
                            check(std::fabs(out[2].lumens - 4.0f) < 0.01f &&
                                      std::fabs(out[3].lumens - 4.0f) < 0.01f,
                                  "'each': one particle's lumens apiece");
                            check(out[0].id != out[1].id && !out[0].shadow,
                                  "stable ids, and unshadowed by default (decision 7)");
                            check(out[0].flicker == 0.0f,
                                  "NOT a flame: spark_frame throws sparks off every flicker it "
                                  "finds, and a spark light calling itself one would feed itself");
                        }
                    }

                    // The ring: emit far past the budget and the OLDEST
                    // fall out, which is decision 3's rule and what a ring
                    // gives for nothing.
                    for (int i = 0; i < 8; ++i) sim.emit(faller, at, up);
                    g.begin();
                    g.cmd->SetDescriptorHeaps(1, heaps);
                    sim.record(g.cmd.Get(), fr, world);
                    sim.record_readback(g.cmd.Get());
                    g.submit();
                    const Particles::Readback* pool2 = sim.map_readback();
                    if (pool2) {
                        int alive = 0;
                        const int b = sim.slice_begin(faller), n = sim.slice_ring(faller);
                        for (int i = b; i < b + n; ++i) if (pool2[i].life > 0.0f) ++alive;
                        REPORT("\nring    64 more emitted into a budget of %d: %d alive\n", n, alive);
                        check(alive == n, "the ring holds exactly its budget, never more");
                    }
                }
            }
        }
    }

    REPORT("\nfailures: %d\n", failures);
    REPORT("\nNot covered here: anything DRAWN, and anything LIT. This mode\n"
           "has no window and no world -- the pool, the table, the\n"
           "simulation and the light groups' arithmetic are what it can\n"
           "see. That the draw puts particles on the screen, and that a\n"
           "group light reaches the ground under a shower, is\n"
           "`--shot ... --particle-burst`; that the GAME's own emitters\n"
           "still call emit is `--fell`.\n");
    if (f) std::fclose(f);
    return failures;
}

}  // namespace engine
