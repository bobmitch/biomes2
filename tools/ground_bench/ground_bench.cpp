// ---------------------------------------------------------------------------
// ADR-036 phase 0: what does it cost a server to have GROUND under 1, 4 and 8
// players who are nowhere near each other?
//
// Windowless, and nothing here links the renderer. For each case it runs a real
// 60 Hz clock while the players move, with `--workers` threads building what the
// game keeps round a player now: collision (here within 48 m; creatures have
// bodies within 38) and the navmesh (192 m, trunks and rocks stamped in).
//
//   ground_bench [--seconds 15] [--workers 3] [--seed 0] [--only check|tiles|run]
//                [--case 0..3] [--mode 0|1|2]
//
// Writes build/ground_bench.txt. Exit code: failed checks.
// ---------------------------------------------------------------------------
#include "engine/nav/nav_tile.h"
#include "engine/server/ground_tile.h"
#include "engine/svdag/brick_store.h"
#include "worldgen/world.h"

#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include "DetourAlloc.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

using Clock = std::chrono::steady_clock;
static double ms_since(Clock::time_point a) { return std::chrono::duration<double, std::milli>(Clock::now() - a).count(); }

static FILE* g_out = nullptr;
static int g_fails = 0;
static void say(const char* f, ...) {
    char b[1024];
    va_list a;
    va_start(a, f);
    std::vsnprintf(b, sizeof b, f, a);
    va_end(a);
    std::printf("%s\n", b);
    std::fflush(stdout);
    if (g_out) { std::fprintf(g_out, "%s\n", b); std::fflush(g_out); }
}
static void check(bool ok, const char* what) {
    if (!ok) ++g_fails;
    say("  %s  %s", ok ? "ok  " : "FAIL", what);
}

// --- the world ---------------------------------------------------------------
static worldgen::ArchetypeTable g_t;
static worldgen::WorldParams g_wp;
static worldgen::SeedWorld g_w;

static float height(float x, float z) {
    return worldgen::terrain_height(g_w, g_wp, g_t, x, z, std::sqrt(x * x + z * z) / g_wp.radius, 0.5f);
}
static int biome_at(float x, float z) {
    int b[4];
    float w[4];
    const int n = worldgen::biome_mix(g_w, g_wp, x, z, b, w);
    int best = -1;
    float bw = 0.0f;
    for (int k = 0; k < n; ++k) if (w[k] > bw) { bw = w[k]; best = b[k]; }
    return best;
}

// --- Jolt, set up as PhysicsWorld sets it up -----------------------------------
namespace {
const JPH::ObjectLayer kStatic = 0, kMoving = 1;
struct BP final : JPH::BroadPhaseLayerInterface {
    JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer l) const override { return JPH::BroadPhaseLayer(JPH::uint8(l)); }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer) const override { return "layer"; }
#endif
};
struct OvB final : JPH::ObjectVsBroadPhaseLayerFilter {
    bool ShouldCollide(JPH::ObjectLayer a, JPH::BroadPhaseLayer b) const override { return a == kMoving || b == JPH::BroadPhaseLayer(1); }
};
struct OvO final : JPH::ObjectLayerPairFilter {
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override { return a == kMoving || b == kMoving; }
};
void trace_none(const char*, ...) {}

struct Phys {
    BP bp;
    OvB ovb;
    OvO ovo;
    JPH::TempAllocatorImpl tmp{32 * 1024 * 1024};
    JPH::JobSystemThreadPool jobs{JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, 2};
    JPH::PhysicsSystem sys;
    Phys() { sys.Init(16384, 0, 16384, 8192, bp, ovb, ovo); sys.SetGravity(JPH::Vec3(0, -9.81f, 0)); }
    JPH::BodyID add(const JPH::Shape* s) {
        JPH::BodyCreationSettings b(s, JPH::RVec3::sZero(), JPH::Quat::sIdentity(), JPH::EMotionType::Static, kStatic);
        return sys.GetBodyInterface().CreateAndAddBody(b, JPH::EActivation::DontActivate);
    }
    void remove(JPH::BodyID id) {
        if (id.IsInvalid()) return;
        sys.GetBodyInterface().RemoveBody(id);
        sys.GetBodyInterface().DestroyBody(id);
    }
    bool down(float x, float y, float z, float len, float& hit) const {
        JPH::RayCastResult r;
        if (!sys.GetNarrowPhaseQuery().CastRay(JPH::RRayCast(JPH::RVec3(x, y, z), JPH::Vec3(0, -len, 0)), r)) return false;
        hit = y - len * r.mFraction;
        return true;
    }
};
}  // namespace

static JPH::ShapeRefC make_shape(const engine::server::GroundInput& in, const engine::server::GroundTile& g) {
    using namespace engine::server;
    if (!g.mesh) {
        JPH::HeightFieldShapeSettings s(g.heights.data(), JPH::Vec3(float(in.tx) * kGroundTile, 0, float(in.tz) * kGroundTile),
                                        JPH::Vec3(0.5f, 1.0f, 0.5f), JPH::uint32(kGroundGrid));
        s.mBlockSize = 2;
        const auto r = s.Create();
        return r.HasError() ? JPH::ShapeRefC() : JPH::ShapeRefC(r.Get());
    }
    JPH::VertexList v;
    JPH::IndexedTriangleList t;
    v.reserve(g.verts.size() / 3);
    for (size_t i = 0; i + 2 < g.verts.size(); i += 3) v.push_back(JPH::Float3(g.verts[i], g.verts[i + 1], g.verts[i + 2]));
    t.reserve(g.tris.size() / 3);
    for (size_t i = 0; i + 2 < g.tris.size(); i += 3) t.push_back(JPH::IndexedTriangle(g.tris[i], g.tris[i + 1], g.tris[i + 2], 0));
    JPH::MeshShapeSettings s(v, t);
    s.mMaxTrianglesPerLeaf = 8;
    const auto r = s.Create();
    return r.HasError() ? JPH::ShapeRefC() : JPH::ShapeRefC(r.Get());
}

// Trunks and rocks a navmesh tile keeps clear of, from the generator alone (what
// has been felled or mined is a lookup the bench leaves out).
static void obstacles(int tx, int tz, std::vector<engine::nav::Obstacle>& out) {
    const float x0 = float(tx) * 64.0f - 4.0f, z0 = float(tz) * 64.0f - 4.0f, x1 = x0 + 72.0f, z1 = z0 + 72.0f;
    const float c = g_t.trees.cell;
    std::vector<worldgen::TreeInstance> trees;
    worldgen::trees_in_cells(g_w, g_wp, g_t, int(std::floor(x0 / c)), int(std::floor(z0 / c)), int(std::ceil(x1 / c)),
                             int(std::ceil(z1 / c)), trees);
    for (const auto& t : trees) {
        engine::nav::Obstacle o;
        o.a[0] = o.b[0] = t.x; o.a[2] = o.b[2] = t.z;
        o.a[1] = t.y - 1.0f; o.b[1] = t.y + t.height * 0.5f;
        o.r = 0.018f * t.height;
        out.push_back(o);
    }
    std::vector<worldgen::RockInstance> rocks;
    for (size_t k = 0; k < g_t.rocks.kinds.size(); ++k) {
        const float rc = g_t.rocks.kinds[k].cell;
        worldgen::rocks_in_cells(g_w, g_wp, g_t, int(k), int(std::floor(x0 / rc)), int(std::floor(z0 / rc)),
                                 int(std::ceil(x1 / rc)), int(std::ceil(z1 / rc)), rocks);
    }
    for (const auto& r : rocks) {
        engine::nav::Obstacle o;
        o.a[0] = o.b[0] = r.x; o.a[2] = o.b[2] = r.z;
        o.a[1] = r.y - 1.0f; o.b[1] = r.ground + r.size * 0.6f;
        o.r = r.size * 0.45f;
        out.push_back(o);
    }
}

static double build_nav(int tx, int tz, bool by_column, engine::nav::TileOutput& out, double* place_ms = nullptr) {
    const auto a = Clock::now();
    engine::nav::TileInput in;
    in.tx = tx; in.tz = tz;
    in.tile_x = tx + 512; in.tile_y = tz + 512;
    in.sea_level = g_t.sea_level;
    in.by_column = by_column;
    obstacles(tx, tz, in.obstacles);
    if (place_ms) *place_ms = ms_since(a);
    std::string err;
    if (!engine::nav::build_tile(g_w, g_wp, g_t, in, out, err)) say("  nav tile %d %d: %s", tx, tz, err.c_str());
    return ms_since(a);
}

// --- where the players are ------------------------------------------------------
struct Site { float x, z, dx, dz; int biome; };
// A spot of each biome, far from the ones already taken, and a heading that
// stays over land.
static std::vector<Site> pick_sites(int n) {
    std::vector<Site> s;
    std::set<int> used;
    uint32_t rng = 0x9E3779B9u;
    auto rnd = [&] { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return float(rng >> 8) / 16777216.0f; };
    for (int pass = 0; pass < 2 && int(s.size()) < n; ++pass)
        for (int tries = 0; tries < 60000 && int(s.size()) < n; ++tries) {
            const float x = (rnd() * 2 - 1) * 9500.0f, z = (rnd() * 2 - 1) * 9500.0f;
            const float h = height(x, z);
            if (h < 4.0f) continue;
            const int b = biome_at(x, z);
            if (b < 0 || (pass == 0 && used.count(b))) continue;
            bool near_one = false;
            for (const Site& o : s) near_one = near_one || std::hypot(o.x - x, o.z - z) < 1500.0f;
            if (near_one) continue;
            int best = 0;
            float bx = 1, bz = 0;
            for (int k = 0; k < 16; ++k) {
                const float a = float(k) * 0.3926991f, dx = std::cos(a), dz = std::sin(a);
                int land = 0;
                for (int m = 1; m <= 16; ++m) land += height(x + dx * 25.0f * m, z + dz * 25.0f * m) > 1.0f;
                if (land > best) { best = land; bx = dx; bz = dz; }
            }
            if (best < 14) continue;
            used.insert(b);
            Site q = {x, z, bx, bz, b};
            s.push_back(q);
        }
    return s;
}

// --- A. is it the right ground? ---------------------------------------------------
static float true_top(float x, float z, float from) {
    // Straight down the true field, finer than the lattice.
    float yp = from, dp = worldgen::terrain_density(g_w, g_wp, g_t, x, yp, z, 0.5f);
    for (float y = from - 0.1f; y > from - 160.0f; y -= 0.1f) {
        const float d = worldgen::terrain_density(g_w, g_wp, g_t, x, y, z, 0.5f);
        if (dp <= 0.0f && d > 0.0f) return y + 0.1f * d / (d - dp);
        dp = d;
    }
    return -1e30f;
}

static void section_check(const std::vector<Site>& sites) {
    say("A. is it the right ground?");
    long long same = 0, total = 0;
    uint32_t rng = 7;
    auto rnd = [&] { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return float(rng >> 8) / 16777216.0f; };
    bool grids = true, navs = true;
    int meshes = 0, fields = 0;
    std::vector<float> err;
    int missed = 0, shifted_off = 0, rays = 0;
    std::vector<float> seam;
    for (const Site& s : sites) {
        Phys ph;
        const int cx = int(std::floor(s.x / 16.0f)), cz = int(std::floor(s.z / 16.0f));
        std::vector<JPH::BodyID> ids;
        for (int dz = 0; dz < 3; ++dz)
            for (int dx = 0; dx < 3; ++dx) {
                engine::server::GroundInput in;
                in.tx = cx + dx; in.tz = cz + dz;
                engine::server::GroundTile a, b;
                engine::server::build_ground(g_w, g_wp, g_t, in, a);
                in.by_column = false;
                engine::server::build_ground(g_w, g_wp, g_t, in, b);
                // A plain column's height is h itself against h by way of two
                // samples and a division: the same to rounding.
                bool eq = a.mesh == b.mesh && a.heights.size() == b.heights.size() && a.verts.size() == b.verts.size() && a.tris == b.tris;
                for (size_t i = 0; eq && i < a.heights.size(); ++i) eq = std::fabs(a.heights[i] - b.heights[i]) < 1e-3f;
                for (size_t i = 0; eq && i < a.verts.size(); ++i) eq = std::fabs(a.verts[i] - b.verts[i]) < 1e-3f;
                grids = grids && eq;
                (a.mesh ? meshes : fields)++;
                ids.push_back(ph.add(make_shape(in, a)));
            }
        ph.sys.OptimizeBroadPhase();
        for (int k = 0; k < 400; ++k) {
            const float x = (float(cx) + 0.1f + 2.8f * rnd()) * 16.0f, z = (float(cz) + 0.1f + 2.8f * rnd()) * 16.0f;
            const float from = height(x, z) + 32.0f;
            const float want = true_top(x, z, from);
            float got = 0;
            ++rays;
            if (!ph.down(x, from, z, 170.0f, got)) { ++missed; continue; }
            err.push_back(std::fabs(got - want));
            if (ph.down(x + 2.0f, from, z, 170.0f, got) && std::fabs(got - want) > 0.25f) ++shifted_off;
        }
        // Down every seam between tiles: no crack to fall through.
        for (int k = 0; k < 200; ++k) {
            const float along = (0.1f + 2.8f * rnd()) * 16.0f, line = float(1 + (k & 1)) * 16.0f;
            const float x = float(cx) * 16.0f + ((k & 2) ? line : along), z = float(cz) * 16.0f + ((k & 2) ? along : line);
            float got = 0;
            ++rays;
            if (!ph.down(x, height(x, z) + 32.0f, z, 170.0f, got)) ++missed;
        }
        for (int k = 0; k < 4000; ++k) {
            const float x = s.x + (rnd() - 0.5f) * 400.0f, z = s.z + (rnd() - 0.5f) * 400.0f;
            const worldgen::DensityColumn c = worldgen::density_column(g_w, g_wp, g_t, x, z, 0.5f);
            const float y = c.h + (rnd() - 0.5f) * 60.0f;
            const float d0 = worldgen::terrain_density(g_w, g_wp, g_t, x, y, z, 0.5f), d1 = worldgen::density_at(g_w, g_wp, g_t, c, y);
            same += std::memcmp(&d0, &d1, 4) == 0;
            ++total;
        }
        engine::nav::TileOutput n0, n1;
        const int nx = int(std::floor(s.x / 64.0f)), nz = int(std::floor(s.z / 64.0f));
        build_nav(nx, nz, false, n0);
        build_nav(nx, nz, true, n1);
        navs = navs && n0.size == n1.size && (n0.size == 0 || std::memcmp(n0.data, n1.data, size_t(n0.size)) == 0);
        dtFree(n0.data);
        dtFree(n1.data);
        for (auto id : ids) ph.remove(id);
    }
    std::sort(err.begin(), err.end());
    const float p50 = err.empty() ? 9.0f : err[err.size() / 2], p99 = err.empty() ? 9.0f : err[err.size() * 99 / 100];
    say("  %d tiles as height grids, %d as meshes; %d rays", fields, meshes, rays);
    say("  off the true surface: median %.1f cm, 99th %.1f cm, worst %.1f cm; aimed 2 m aside %.0f%% are over 25 cm off",
        p50 * 100, p99 * 100, err.empty() ? 0.0f : err.back() * 100, 100.0 * shifted_off / (std::max)(size_t(1), err.size()));
    check(same == total, "a column sample is terrain_density bit for bit");
    check(grids, "a tile built by column is the tile built sample by sample (1 mm)");
    check(navs, "a navmesh tile built by column is the same bytes");
    check(missed == 0, "every ray lands, seams between tiles included");
    check(p50 < 0.05f && p99 < 0.5f, "the ground is where the field says (median 5 cm, 99th 50 cm)");
    check(shifted_off * 4 > int(err.size()), "... and the check can tell: 2 m aside it is not");
}

// --- B. a tile of each biome ---------------------------------------------------
static void section_tiles(const std::vector<Site>& sites) {
    say("");
    say("B. one tile, on one idle core (ms). Now: sample by sample, as the navmesh does it today");
    say("  %-12s | collision 16 m: now  by column  shape  mesh | navmesh 64 m: now  by column  of it trees and rocks", "biome");
    for (const Site& s : sites) {
        double c0 = 0, c1 = 0, cs = 0, n0 = 0, n1 = 0, np = 0;
        int mesh = 0, nc = 0, nn = 0;
        for (int k = 0; k < 16; ++k) {
            engine::server::GroundInput in;
            in.tx = int(std::floor(s.x / 16.0f)) + (k & 3) * 2; in.tz = int(std::floor(s.z / 16.0f)) + (k >> 2) * 2;
            engine::server::GroundTile g;
            engine::server::build_ground(g_w, g_wp, g_t, in, g);
            c1 += g.ms;
            mesh += g.mesh;
            const auto a = Clock::now();
            const auto sh = make_shape(in, g);
            cs += ms_since(a);
            in.by_column = false;
            engine::server::build_ground(g_w, g_wp, g_t, in, g);
            c0 += g.ms;
            ++nc;
        }
        for (int k = 0; k < 4; ++k) {
            engine::nav::TileOutput o;
            double p = 0;
            const int tx = int(std::floor(s.x / 64.0f)) + (k & 1), tz = int(std::floor(s.z / 64.0f)) + (k >> 1);
            n0 += build_nav(tx, tz, false, o);
            dtFree(o.data);
            n1 += build_nav(tx, tz, true, o, &p);
            dtFree(o.data);
            np += p;
            ++nn;
        }
        say("  %-12s | %19.1f %10.1f %6.2f %4d%% | %17.0f %10.0f %10.0f", g_t[size_t(s.biome)].name.c_str(), c0 / nc, c1 / nc, cs / nc,
            100 * mesh / nc, n0 / nn, n1 / nn, np / nn);
    }
}

// --- C. digs --------------------------------------------------------------------
static void section_dig(const std::vector<Site>& sites) {
    say("");
    say("C. a dig: every collision tile it touches rebuilt, on one core");
    double worst = 0, sum = 0;
    int n = 0;
    bool lower = true;
    for (const Site& s : sites) {
        engine::BrickStore store;
        const float x = std::floor(s.x) + 0.0f, z = std::floor(s.z) + 0.0f;
        const float top = true_top(x, z, height(x, z) + 32.0f);
        auto base = [&](const int* v, size_t count, float* out) {
            for (size_t i = 0; i < count; ++i)
                out[i] = worldgen::terrain_density(g_w, g_wp, g_t, float(v[i * 3]) * 0.5f, float(v[i * 3 + 1]) * 0.5f, float(v[i * 3 + 2]) * 0.5f, 0.5f);
        };
        // A pit three metres across, as a player with a pick leaves it.
        float lo[3], hi[3];
        for (int k = 0; k < 40; ++k)
            store.edit_sphere(x + float(k % 4) * 0.5f, top - float(k / 16) * 0.5f, z + float((k / 4) % 4) * 0.5f, 1.0f, -1.0f, 0, base, lo, hi);
        const auto a = Clock::now();
        Phys ph;
        std::vector<JPH::BodyID> ids;
        const double setup = ms_since(a);
        const auto b = Clock::now();
        for (int tz = int(std::floor((lo[2] - 0.5f) / 16.0f)); tz <= int(std::floor(hi[2] / 16.0f)); ++tz)
            for (int tx = int(std::floor((lo[0] - 0.5f) / 16.0f)); tx <= int(std::floor(hi[0] / 16.0f)); ++tx) {
                engine::server::GroundInput in;
                in.tx = tx; in.tz = tz;
                const float bl[3] = {float(tx) * 16.0f, -1000.0f, float(tz) * 16.0f}, bh[3] = {bl[0] + 17.0f, 1000.0f, bl[2] + 17.0f};
                std::vector<engine::BrickKey> keys;
                store.bricks_in_box(bl, bh, keys);
                for (const auto& k : keys) in.bricks.push_back(std::make_pair(k, std::make_shared<engine::Brick>(*store.find(k))));
                engine::server::GroundTile g;
                engine::server::build_ground(g_w, g_wp, g_t, in, g);
                ids.push_back(ph.add(make_shape(in, g)));
            }
        const double ms = ms_since(b);
        (void)setup;
        sum += ms;
        worst = (std::max)(worst, ms);
        ++n;
        float got = 0;
        lower = lower && ph.down(x + 0.75f, top + 20.0f, z + 0.75f, 60.0f, got) && got < top - 0.8f;
    }
    say("  mean %.1f ms, worst %.1f ms", sum / n, worst);
    check(lower, "the pit's floor is under where the ground was");
}

// --- D. the run -------------------------------------------------------------------
struct Key { int kind, x, z; bool operator<(const Key& o) const { return kind != o.kind ? kind < o.kind : (x != o.x ? x < o.x : z < o.z); } };
struct Done { Key k; JPH::ShapeRefC shape; unsigned char* nav; int nav_size; double ms; };

struct Pool {
    std::mutex mu;
    std::condition_variable cv;
    std::map<std::pair<float, Key>, bool> q;     // by distance; collision ahead of navmesh
    std::vector<Done> done;
    std::vector<std::thread> th;
    bool stop = false, by_column = true;
    explicit Pool(int n, bool col) : by_column(col) {
        for (int i = 0; i < n; ++i) th.emplace_back([this] { run(); });
    }
    ~Pool() {
        { std::lock_guard<std::mutex> l(mu); stop = true; }
        cv.notify_all();
        for (auto& t : th) t.join();
        for (auto& d : done) dtFree(d.nav);
    }
    void run() {
        for (;;) {
            Key k;
            {
                std::unique_lock<std::mutex> l(mu);
                cv.wait(l, [this] { return stop || !q.empty(); });
                if (stop) return;
                k = q.begin()->first.second;
                q.erase(q.begin());
            }
            Done d = {k, JPH::ShapeRefC(), nullptr, 0, 0};
            const auto a = Clock::now();
            if (k.kind == 0) {
                engine::server::GroundInput in;
                in.tx = k.x; in.tz = k.z; in.by_column = by_column;
                engine::server::GroundTile g;
                engine::server::build_ground(g_w, g_wp, g_t, in, g);
                d.shape = make_shape(in, g);
            } else {
                engine::nav::TileOutput o;
                build_nav(k.x, k.z, by_column, o);
                d.nav = o.data;
                d.nav_size = o.size;
            }
            d.ms = ms_since(a);
            std::lock_guard<std::mutex> l(mu);
            done.push_back(d);
        }
    }
};

struct Tile { bool ready = false; JPH::BodyID body; unsigned char* nav = nullptr; int bytes = 0; };

static float square_dist(float px, float pz, const Key& k, float size) {
    const float x0 = float(k.x) * size, z0 = float(k.z) * size;
    const float qx = (std::max)(x0, (std::min)(px, x0 + size)), qz = (std::max)(z0, (std::min)(pz, z0 + size));
    return std::hypot(qx - px, qz - pz);
}

static double pct(std::vector<double> v, double p) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[size_t(p * double(v.size() - 1))];
}

static void run_case(const char* name, std::vector<Site> pl, float speed, int workers, bool by_column, double seconds) {
    const float kCol = 48.0f, kNav = 192.0f;
    Phys ph;
    std::map<Key, Tile> tiles;
    JPH::Ref<JPH::Shape> cap = new JPH::CapsuleShape(0.5f, 0.35f);
    JPH::Ref<JPH::Shape> log = new JPH::CapsuleShape(1.2f, 0.2f);
    struct Mob { JPH::Ref<JPH::CharacterVirtual> c; int p; float a; };
    std::vector<Mob> mobs;
    std::vector<std::pair<JPH::BodyID, int> > logs;
    double work = 0, place = 0, step_sum = 0;
    std::vector<double> tick_ms, step_ms;
    double cold_near = -1, cold_col = -1, cold_nav = -1;
    double gap_col = 1e9, gap_nav = 1e9;
    long late_ticks = 0, ticks = 0, moving_ticks = 0;
    double work_moving = 0, moving_s = 0;
    {
        Pool pool(workers, by_column);
        const auto t0 = Clock::now();
        bool moving = false;
        Clock::time_point move0 = t0;
        for (;;) {
            const auto a = Clock::now();
            const double at = ms_since(t0);
            if (moving && ms_since(move0) > seconds * 1000.0) break;
            if (at > 240000.0) { say("  gave up after 240 s"); break; }
            // what has landed
            std::vector<Done> got;
            { std::lock_guard<std::mutex> l(pool.mu); got.swap(pool.done); }
            for (Done& d : got) {
                work += d.ms;
                if (moving) work_moving += d.ms;
                auto it = tiles.find(d.k);
                if (it == tiles.end()) { dtFree(d.nav); continue; }
                it->second.ready = true;
                if (d.shape != nullptr) it->second.body = ph.add(d.shape);
                it->second.nav = d.nav;
                it->second.bytes = d.nav_size;
            }
            // what is wanted, by the nearest player
            float miss_col = 1e9f, miss_nav = 1e9f;
            std::map<std::pair<float, Key>, bool> q;
            for (int kind = 0; kind < 2; ++kind) {
                const float size = kind ? 64.0f : 16.0f, reach = kind ? kNav : kCol;
                for (const Site& p : pl) {
                    const int cx = int(std::floor(p.x / size)), cz = int(std::floor(p.z / size)), r = int(std::ceil(reach / size));
                    for (int dz = -r; dz <= r; ++dz)
                        for (int dx = -r; dx <= r; ++dx) {
                            const Key k = {kind, cx + dx, cz + dz};
                            const float d = square_dist(p.x, p.z, k, size);
                            if (d > reach) continue;
                            Tile& t = tiles[k];
                            if (t.ready) continue;
                            (kind ? miss_nav : miss_col) = (std::min)(kind ? miss_nav : miss_col, d);
                            q[std::make_pair(d + (kind ? 24.0f : 0.0f), k)] = true;
                        }
                }
            }
            {
                // Re-asked every tick, nearest first; one being built is skipped by its flag.
                std::lock_guard<std::mutex> l(pool.mu);
                static std::set<Key> asked;
                if (ticks == 0) asked.clear();
                for (const Done& d : got) asked.erase(d.k);
                std::set<Key> queued;
                for (const auto& e : pool.q) queued.insert(e.first.second);
                pool.q.clear();
                for (const auto& e : q) {
                    if (asked.count(e.first.second) && !queued.count(e.first.second)) continue;   // out with a worker
                    asked.insert(e.first.second);
                    pool.q[e.first] = true;
                }
            }
            pool.cv.notify_all();
            for (auto it = tiles.begin(); it != tiles.end();) {
                const float size = it->first.kind ? 64.0f : 16.0f, reach = it->first.kind ? kNav + 96.0f : kCol + 24.0f;
                bool keep = !it->second.ready;
                for (const Site& p : pl) keep = keep || square_dist(p.x, p.z, it->first, size) <= reach;
                if (keep) { ++it; continue; }
                ph.remove(it->second.body);
                dtFree(it->second.nav);
                it = tiles.erase(it);
            }
            place += ms_since(a);
            if (cold_near < 0 && miss_col > 24.0f) cold_near = at;
            if (cold_col < 0 && miss_col > kCol) cold_col = at;
            if (cold_nav < 0 && miss_nav > kNav && miss_col > kCol) cold_nav = at;
            // Settled: put the creatures and logs in, and set off.
            if (cold_nav >= 0 && !moving) {
                moving = true;
                move0 = Clock::now();
                for (size_t i = 0; i < pl.size(); ++i)
                    for (int k = 0; k < 14; ++k) {
                        const float ang = float(k) * 0.449f, r = 6.0f + float(k) * 1.6f, x = pl[i].x + std::cos(ang) * r, z = pl[i].z + std::sin(ang) * r;
                        float y = height(x, z);
                        ph.down(x, y + 32.0f, z, 80.0f, y);
                        if (k < 6) {
                            JPH::Ref<JPH::CharacterVirtualSettings> cs = new JPH::CharacterVirtualSettings();
                            cs->mShape = cap;
                            cs->mMaxSlopeAngle = 0.87f;
                            Mob m = {new JPH::CharacterVirtual(cs, JPH::RVec3(x, y + 1.0f, z), JPH::Quat::sIdentity(), &ph.sys), int(i), ang};
                            mobs.push_back(m);
                        } else {
                            JPH::BodyCreationSettings b(log, JPH::RVec3(x, y + 2.0f, z), JPH::Quat::sRotation(JPH::Vec3::sAxisX(), 1.5f), JPH::EMotionType::Dynamic, kMoving);
                            logs.push_back(std::make_pair(ph.sys.GetBodyInterface().CreateAndAddBody(b, JPH::EActivation::Activate), int(i)));
                        }
                    }
            }
            if (moving) {
                const auto s0 = Clock::now();
                const float dt = 1.0f / 60.0f;
                JPH::BodyInterface& bi = ph.sys.GetBodyInterface();
                for (Mob& m : mobs) {
                    // Six creatures keep up with each player; one left behind is put back beside them.
                    const Site& p = pl[size_t(m.p)];
                    const float gx = p.x + std::cos(m.a) * 9.0f, gz = p.z + std::sin(m.a) * 9.0f;
                    const JPH::RVec3 at3 = m.c->GetPosition();
                    float dx = gx - float(at3.GetX()), dz = gz - float(at3.GetZ());
                    const float dl = std::hypot(dx, dz) + 1e-4f;
                    if (dl > 30.0f) {
                        float y = height(gx, gz);
                        ph.down(gx, y + 32.0f, gz, 80.0f, y);
                        m.c->SetPosition(JPH::RVec3(gx, y + 1.0f, gz));
                    }
                    const float sp = (std::min)(9.0f, dl * 2.0f);
                    JPH::Vec3 v(dx / dl * sp, m.c->GetLinearVelocity().GetY() - 9.81f * dt, dz / dl * sp);
                    if (m.c->GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround) v.SetY(0.0f);
                    m.c->SetLinearVelocity(v);
                    JPH::CharacterVirtual::ExtendedUpdateSettings us;
                    m.c->ExtendedUpdate(dt, JPH::Vec3(0, -9.81f, 0), us, ph.sys.GetDefaultBroadPhaseLayerFilter(kMoving),
                                        ph.sys.GetDefaultLayerFilter(kMoving), {}, {}, ph.tmp);
                }
                if (ticks % 120 == 0)
                    for (auto& l : logs) {   // thrown again beside their player, so they are always falling and rolling
                        const Site& p = pl[size_t(l.second)];
                        float y = height(p.x + 4.0f, p.z);
                        ph.down(p.x + 4.0f, y + 32.0f, p.z, 80.0f, y);
                        bi.SetPositionAndRotation(l.first, JPH::RVec3(p.x + 4.0f, y + 3.0f + float(l.first.GetIndex() % 8), p.z),
                                                  JPH::Quat::sRotation(JPH::Vec3::sAxisX(), 1.5f), JPH::EActivation::Activate);
                        bi.SetLinearVelocity(l.first, JPH::Vec3(2, 0, 1));
                    }
                ph.sys.Update(dt, 1, &ph.tmp, &ph.jobs);
                const double sm = ms_since(s0);
                step_ms.push_back(sm);
                step_sum += sm;
                tick_ms.push_back(ms_since(a));
                gap_col = (std::min)(gap_col, double(miss_col));
                gap_nav = (std::min)(gap_nav, double(miss_nav));
                late_ticks += miss_col < 38.0f;
                ++moving_ticks;
                for (Site& p : pl) { p.x += p.dx * speed / 60.0f; p.z += p.dz * speed / 60.0f; }
            }
            ++ticks;
            const auto next = a + std::chrono::microseconds(16667);
            std::this_thread::sleep_until(next);
        }
        moving_s = ms_since(move0) / 1000.0;
    }
    size_t ns = 0, nb = 0;
    long long shape_bytes = 0, nav_bytes = 0;
    for (auto& t : tiles) {
        if (t.first.kind) { ++nb; nav_bytes += t.second.bytes; }
        else {
            ++ns;
            if (!t.second.body.IsInvalid()) {
                JPH::BodyLockRead l(ph.sys.GetBodyLockInterface(), t.second.body);
                if (l.Succeeded()) shape_bytes += (long long)l.GetBody().GetShape()->GetStats().mSizeBytes;
            }
        }
        dtFree(t.second.nav);
    }
    char gc[32], gn[32];
    std::snprintf(gc, sizeof gc, gap_col > 48.0 ? "none" : "%.0f m", gap_col);
    std::snprintf(gn, sizeof gn, gap_nav > 192.0 ? "none" : "%.0f m", gap_nav);
    say("  %-26s | %5.2f %5.2f %6.1f | %5.2f | %6s %5.1f%% %6s | %5.2f %5.2f %5.2f | %5.2f | %4zu %4zu %5.1f", name, cold_near / 1000.0, cold_col / 1000.0,
        cold_nav / 1000.0, work_moving / 1000.0 / (std::max)(0.001, moving_s), gc, 100.0 * late_ticks / (std::max)(1L, moving_ticks), gn, pct(tick_ms, 0.5),
        pct(tick_ms, 0.99), pct(tick_ms, 1.0), pct(step_ms, 0.5), ns, nb, double(shape_bytes + nav_bytes) / 1048576.0);
    (void)work; (void)place; (void)step_sum;
}

int main(int argc, char** argv) {
    double seconds = 15.0;
    int only_case = -1, only_mode = 1;   // --case 0..3; --mode 0 today's way, 1 by column, 2 both
    int workers = 3;
    unsigned long long seed = 0;
    std::string only;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (!std::strcmp(argv[i], "--seconds")) seconds = std::atof(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--workers")) workers = std::atoi(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--seed")) seed = std::strtoull(argv[i + 1], nullptr, 10);
        else if (!std::strcmp(argv[i], "--case")) only_case = std::atoi(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--mode")) only_mode = std::atoi(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--only")) only = argv[i + 1];
    }
    // Each part a report of its own, so a part run alone does not wipe the others.
    g_out = std::fopen(("build/ground_bench" + (only.empty() ? only : "_" + only) + (only_case < 0 ? "" : std::to_string(only_case)) + ".txt").c_str(), "w");
    JPH::RegisterDefaultAllocator();
    JPH::Trace = trace_none;
    JPH::Factory::sInstance = new JPH::Factory();
    JPH::RegisterTypes();
    try {
        g_t = worldgen::load_archetypes("worldgen/data/archetypes.json");
    } catch (const std::exception& e) {
        say("archetypes.json: %s", e.what());
        return 1;
    }
    g_wp.grid = 1024;   // the engine's own
    const auto a = Clock::now();
    g_w = worldgen::build_world(seed, g_wp, g_t, worldgen::AssignParams());
    say("seed %llu built in %.0f ms; %u hardware threads", seed, ms_since(a), std::thread::hardware_concurrency());
    const std::vector<Site> sites = pick_sites(8);
    for (const Site& s : sites) say("  player at (%.0f, %.0f), %s, %.0f m up", s.x, s.z, g_t[size_t(s.biome)].name.c_str(), height(s.x, s.z));
    if (sites.size() < 8) { say("VOID: only %zu places found", sites.size()); return 1; }
    say("");
    if (only.empty() || only == "check") section_check(sites);
    if (only.empty() || only == "tiles") { section_tiles(sites); section_dig(sites); }
    if (only.empty() || only == "run") {
        const worldgen::SpawnPoint sp = worldgen::find_spawn(g_w, g_wp, g_t);
        Site home = sites[0];
        home.x = sp.x; home.z = sp.z;
        std::vector<Site> four(sites.begin(), sites.begin() + 4), together(8, sites[0]);
        for (int k = 0; k < 8; ++k) { together[size_t(k)].x += float(k % 3) * 8.0f; together[size_t(k)].z += float(k / 3) * 8.0f; }
        say("");
        say("D. %.0f s at 60 Hz, everyone sprinting (8 m/s), six creatures and eight falling logs each", seconds);
        say("  arrive: seconds until every player has ground to 24 m, to 48 m, and the navmesh too");
        say("  cores: worker time a second.  gap: nearest missing ground, share of ticks with any missing inside");
        say("  38 m, nearest missing navmesh.  tick: ms of the server's own thread, median / 99th / worst");
        say("  %-26s | %-18s | cores | %-20s | %-17s | phys  | tiles  nav  MB", "", "arrive", "gap", "tick");
        for (int mode = 0; mode < 2; ++mode) {
            const bool col = mode == 1;
            if (only_mode != 2 && only_mode != mode) continue;
            say("  %d workers, %s", workers, col ? "by column" : "as the navmesh is built today");
            if (only_case < 0 || only_case == 0) run_case("1 player, at the start", std::vector<Site>(1, home), 8.0f, workers, col, seconds);
            if (only_case < 0 || only_case == 1) run_case("4 players, apart", four, 8.0f, workers, col, seconds);
            if (only_case < 0 || only_case == 2) run_case("8 players, apart", sites, 8.0f, workers, col, seconds);
            if (only_case < 0 || only_case == 3) run_case("8 players, together", together, 8.0f, workers, col, seconds);
        }
    }
    say("");
    say("%d failure%s", g_fails, g_fails == 1 ? "" : "s");
    std::fclose(g_out);
    return g_fails;
}
