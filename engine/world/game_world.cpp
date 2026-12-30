#include "engine/world/game_world.h"
#include "engine/world/background.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>

namespace engine {

namespace {
const char* kArchetypes = "worldgen/data/archetypes.json";
void pause_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
}  // namespace

GameWorld::~GameWorld() { shutdown(); }

bool GameWorld::open(uint64_t seed, std::string& error, int tree_threads, int rock_threads) {
    if (!ground_.build(seed, error)) return false;
    if (!weather_.load(kArchetypes, error)) return false;
    weather_.set_seed(ground_.field_id());
    update_weather(0.0);
    if (!forage_.init(kArchetypes, error)) return false;
    forage_.set_world(&ground_.world(), &ground_.params(), &ground_.table());
    // Three workers for the trees: the first fill of a 500 m radius is ~300
    // tiles, and nobody waits on them.
    tree_field_.init(&ground_, tree_threads);
    rock_field_.init(&ground_, rock_threads);
    drops_.init();
    return true;
}

void GameWorld::shutdown() {
    if (async_dig_.joinable()) async_dig_.join();
    forage_.shutdown();
    tree_field_.shutdown();
    rock_field_.shutdown();
}

// --- the weather ---------------------------------------------------------------

void GameWorld::update_weather(double t) {
    weather_now_ = weather_.at(t);
    sea_ = weather_.sea(weather_now_);
    // The swash (water_wave.h): how far up the beach the uprush runs. Stockdon
    // et al.'s fit for gentle (dissipative) beaches, 0.043 sqrt(H L) over the
    // sea's significant height and a ~100 m wave: 0.25 m at Hs 0.3, 0.75 at 3.
    // 0.7 Hs, a steep beach's run-up, put a 2 m sheet up a meadow coast in a
    // storm. Never less than a 12 cm lap nor more than 1.2 m.
    for (int k = 0; k < WW_SWASH_TRAINS; ++k) swash_.amp[k] = sea_.amp[k];
    {
        const float r = 0.043f * std::sqrt(ww_significant_height(sea_) * 100.0f);
        swash_.runup = r < 0.12f ? 0.12f : (r > 1.2f ? 1.2f : r);
    }
    weather_t_ = t;
}

// --- what stands on the ground, tile by tile -------------------------------------

std::vector<StreamAt> GameWorld::stream_round(float x, float z, float radius) const {
    std::vector<StreamAt> at;
    if (radius > 0.0f) at.push_back(StreamAt{x, z, radius});
    for (const std::array<float, 2>& p : people_) at.push_back(StreamAt{p[0], p[1], kPeopleReach});
    return at;
}

void GameWorld::stream_rocks(float x, float z, float radius, bool wait) {
    if (!rocks_on_) return;
    const std::vector<StreamAt> at = stream_round(x, z, radius);
    rock_field_.update(at);
    for (int i = 0; wait && i < 4000 && !rock_field_.settled(); ++i) {
        pause_ms(2);
        rock_field_.update(at);
    }
}

void GameWorld::stream_trees(float x, float z, float radius, bool wait) {
    const std::vector<StreamAt> at = stream_round(x, z, radius);
    if (!wait) {
        tree_field_.update(at);
        return;
    }
    for (int i = 0; i < 4000 && !tree_field_.settled(); ++i) {
        pause_ms(2);
        tree_field_.update(at);
    }
}

void GameWorld::stream_forage(float x, float z, float radius, bool wait, const Forage::BoxFn& on_new) {
    if (forage_on_) forage_.update(stream_round(x, z, radius), wait, on_new);
}

// --- digging -----------------------------------------------------------------------

bool GameWorld::save_edits(const char* path, std::string& error) const {
    return edits_.save(path, ground_.field_id(), error);
}

bool GameWorld::load_edits(const char* path, std::string& error, bool& field_mismatch) {
    finish_async_dig(true);   // a crater in flight lands first, and is then replaced
    {
        std::unique_lock<std::shared_mutex> lock(edits_mutex_);
        if (!edits_.load(path, ground_.field_id(), error, field_mismatch)) return false;
    }
    digs_.clear();
    digs_lost_ = true;
    if (on_edits_loaded_) on_edits_loaded_();
    return true;
}

// The field at the lattice points an edit asks about: on every core for a
// big dig (an 8 m one asks ~13 thousand), in place for a small one, where
// starting threads would cost more than it saves. Safe off the main thread:
// the field is a pure function of the world, which never changes.
std::function<void(const int*, size_t, float*)> GameWorld::edit_base(bool background) const {
    return [this, background](const int* xyz, size_t n, float* out) {
        auto run = [this, xyz, out](size_t a, size_t b) {
            for (size_t k = a; k < b; ++k)
                out[k] = ground_.density(float(xyz[3 * k]) * kEditVoxel, float(xyz[3 * k + 1]) * kEditVoxel,
                                        float(xyz[3 * k + 2]) * kEditVoxel, kEditVoxel);
        };
        unsigned nt = std::thread::hardware_concurrency();
        nt = nt ? nt : 4;
        // In the background, a quarter of the cores: on every one of them
        // the plan starved the frame it ran beside -- 50-63 ms where the
        // frames round it took 8 (--crater-test) -- and on half it still did,
        // one run in two. The render thread, the driver and the navmesh's,
        // trees' and flood's workers want the rest, and the plan has the
        // whole of the bolt's flash (1.2 s) to land in.
        if (background) nt = (std::max)(1u, nt / 4u);
        if (n < 256 || nt < 2) {
            run(0, n);
            return;
        }
        std::vector<std::thread> pool;
        const size_t per = (n + nt - 1) / nt;
        for (unsigned t = 0; t < nt; ++t) {
            const size_t a = size_t(t) * per, b = (std::min)(n, a + per);
            if (a < b) pool.emplace_back(run, a, b);
        }
        for (std::thread& t : pool) t.join();
    };
}

// Over this nothing the generator makes is rock, so a dig need not write the
// sky it passes through (edit_sphere, SeedGround::air_above). BIOMES_DIG_SKY=1
// writes the sky as before: the A/B for the skip.
std::function<float(float, float, float, float)> GameWorld::edit_air_above() const {
    static const bool write_sky = std::getenv("BIOMES_DIG_SKY") != nullptr;
    if (write_sky) return nullptr;
    return [this](float x0, float z0, float x1, float z1) { return ground_.air_above(x0, z0, x1, z1); };
}

void GameWorld::dig_done(const DigOp& d, const float lo[3], const float hi[3]) {
    if (digs_.size() >= Touched::kMost) { digs_.clear(); digs_lost_ = true; }
    if (!digs_lost_) digs_.push_back(d);
    told(lo, hi);
}

bool GameWorld::take_digs(std::vector<DigOp>& out) {
    out.clear();
    out.swap(digs_);
    const bool lost = digs_lost_;
    digs_lost_ = false;
    return lost;
}

void GameWorld::put_brick(const BrickKey& k, const Brick* b) {
    finish_async_dig(true);
    {
        std::unique_lock<std::shared_mutex> lock(edits_mutex_);
        edits_.put(k, b);
    }
    const float side = float(kBrickSide) * kEditVoxel;
    const float lo[3] = {float(k.x) * side - kEditVoxel, float(k.y) * side - kEditVoxel, float(k.z) * side - kEditVoxel};
    const float hi[3] = {lo[0] + side + kEditVoxel, lo[1] + side + kEditVoxel, lo[2] + side + kEditVoxel};
    told(lo, hi);
}

void GameWorld::told(const float lo[3], const float hi[3]) {
    for (int k = 0; k < 3; ++k) {
        last_dig_lo_[k] = lo[k];
        last_dig_hi_[k] = hi[k];
        dug_lo_[k] = dug_any_ ? (std::min)(dug_lo_[k], lo[k]) : lo[k];
        dug_hi_[k] = dug_any_ ? (std::max)(dug_hi_[k], hi[k]) : hi[k];
    }
    dug_any_ = true;
    ++dig_serial_;
    if (on_edit_) on_edit_(lo, hi);
}

bool GameWorld::dig(float x, float y, float z, float radius, float strength,
                   unsigned char material) {
    // A plan worked out against the store as it was must land before anything
    // else writes it, or its "what is there now" is stale.
    finish_async_dig(true);
    float lo[3], hi[3];
    {
        std::unique_lock<std::shared_mutex> lock(edits_mutex_);   // the flood's worker reads the edits
        if (!edits_.edit_sphere(x, y, z, radius, strength, material, edit_base(), lo, hi, edit_air_above()))
            return false;
    }
    dig_done(DigOp{{x, y, z}, radius, strength, material}, lo, hi);
    return true;
}

bool GameWorld::dig_async(float x, float y, float z, float radius, float strength, unsigned char material) {
    if (async_dig_.joinable()) return false;   // one at a time
    async_ready_ = false;
    async_ok_ = false;
    async_ms_ = 0.0;
    async_op_ = DigOp{{x, y, z}, radius, strength, material};
    async_dig_ = std::thread([this, x, y, z, radius, strength, material]() {
        background::begin();
        const auto t0 = std::chrono::steady_clock::now();
        // Reads only: the main thread writes nothing while this runs (dig()
        // and load_edits() wait for it), and the flood's worker only reads.
        async_ok_ = edits_.plan_sphere(x, y, z, radius, strength, material, edit_base(true), edit_air_above(),
                                       async_plan_);
        async_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        async_ready_ = true;
    });
    return true;
}

bool GameWorld::prepare_dig(float x, float y, float z, float radius, float strength, unsigned char material) {
    if (!dig_async(x, y, z, radius, strength, material)) return false;
    async_hold_ = true;
    return true;
}

bool GameWorld::commit_prepared_dig() {
    if (!async_hold_ || !async_dig_.joinable()) return false;
    async_hold_ = false;   // lands on the next finish_async_dig
    return true;
}

bool GameWorld::finish_async_dig(bool wait) {
    if (!async_dig_.joinable()) return false;
    if (async_hold_) {
        if (!wait) return false;
        // A write is about to happen under a HELD plan: the plan describes
        // the store as it was, so it is thrown away, not landed (game_world.h).
        async_dig_.join();
        async_hold_ = false;
        async_plan_ = BrickStore::SpherePlan();
        ++held_discarded_;
        return false;
    }
    if (!wait && !async_ready_.load()) return false;
    async_dig_.join();
    if (!async_ok_) return false;
    const auto t0 = std::chrono::steady_clock::now();
    {
        std::unique_lock<std::shared_mutex> lock(edits_mutex_);
        edits_.apply(async_plan_);
    }
    async_apply_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    dig_done(async_op_, async_plan_.lo, async_plan_.hi);
    async_plan_ = BrickStore::SpherePlan();
    return true;
}

namespace {
// The field at one lattice corner, as the LOD 0 mesher evaluates it there.
float lattice_density(const BrickStore& e, const SeedGround& w, int vx, int vy, int vz) {
    float d = 0.0f;
    if (e.edited_at(vx, vy, vz, d)) return d;
    return w.density(float(vx) * kEditVoxel, float(vy) * kEditVoxel, float(vz) * kEditVoxel, kEditVoxel);
}
}  // namespace

float GameWorld::edited_density(float x, float y, float z) const {
    const float fx = x / kEditVoxel, fy = y / kEditVoxel, fz = z / kEditVoxel;
    const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy)), z0 = int(std::floor(fz));
    // Most of the world has no edit within a voxel: one field call, not eight.
    bool any = false;
    float tmp;
    for (int c = 0; c < 8 && !any; ++c)
        any = edits_.edited_at(x0 + (c & 1), y0 + ((c >> 1) & 1), z0 + ((c >> 2) & 1), tmp);
    if (!any) return ground_.density(x, y, z, kEditVoxel);
    const float tx = fx - float(x0), ty = fy - float(y0), tz = fz - float(z0);
    float acc = 0.0f;
    for (int c = 0; c < 8; ++c) {
        const int ox = c & 1, oy = (c >> 1) & 1, oz = (c >> 2) & 1;
        const float wgt = (ox ? tx : 1.0f - tx) * (oy ? ty : 1.0f - ty) * (oz ? tz : 1.0f - tz);
        acc += wgt * lattice_density(edits_, ground_, x0 + ox, y0 + oy, z0 + oz);
    }
    return acc;
}

bool GameWorld::aim_terrain(const float from[3], const float dir[3], float reach,
                           float hit[3], float& dist) const {
    auto at = [&](float t) {
        return edited_density(from[0] + dir[0] * t, from[1] + dir[1] * t, from[2] + dir[2] * t);
    };
    float t0 = 0.0f;
    float d = at(0.0f);
    if (d > 0.0f) return false;   // the eye is in rock
    // Density is roughly metres to the surface in air, but layer 6's
    // overhangs make it no strict bound: half of it, capped at a metre and
    // never under 10 cm, so a 0.5 m feature is not stepped over.
    float t1 = -1.0f;
    for (float t = 0.0f; t < reach;) {
        const float step = (std::min)(1.0f, (std::max)(0.1f, -0.5f * d));
        t += step;
        if (t > reach) t = reach;
        d = at(t);
        if (d > 0.0f) { t1 = t; break; }
        t0 = t;
        if (t >= reach) break;
    }
    if (t1 < 0.0f) return false;
    for (int it = 0; it < 16; ++it) {
        const float tm = 0.5f * (t0 + t1);
        if (at(tm) > 0.0f) t1 = tm; else t0 = tm;
    }
    dist = t1;
    for (int k = 0; k < 3; ++k) hit[k] = from[k] + dir[k] * t1;
    return true;
}


float GameWorld::ground_below(float x, float z, float from_y, bool with_edits) const {
    // The edited field, or the generated one alone (what stood there first).
    auto dens = [&](float y) {
        return with_edits ? edited_density(x, y, z) : ground_.density(x, y, z, kEditVoxel);
    };
    // From half a metre over the base: air there unless something overhangs.
    float ya = from_y + 0.5f;
    float d = dens(ya);
    if (d > 0.0f) return from_y;
    const float floor_y = from_y - 200.0f;
    for (float y = ya; y > floor_y;) {
        const float step = (std::min)(1.0f, (std::max)(0.05f, -0.5f * d));
        y -= step;
        d = dens(y);
        if (d > 0.0f) {
            float yr = y;
            for (int it = 0; it < 12; ++it) {
                const float ym = 0.5f * (ya + yr);
                if (dens(ym) > 0.0f) yr = ym; else ya = ym;
            }
            return (std::min)(from_y, 0.5f * (ya + yr));
        }
        ya = y;
    }
    return from_y;
}

bool GameWorld::aim_forage(const float eye[3], const float dir[3], const float hand[3], float reach,
                          Forage::Hit& out) const {
    if (!forage_on_) return false;
    float hit[3], occ = 1e30f;
    if (!aim_terrain(eye, dir, 60.0f, hit, occ)) occ = 1e30f;
    return forage_.aim(eye, dir, hand, reach, occ, game_time_, out);
}

bool GameWorld::aim_forage_strike(const float eye[3], const float dir[3], const float hand[3], float reach,
                                 Forage::Hit& out) const {
    if (!forage_on_) return false;
    float hit[3], occ = 1e30f;
    if (!aim_terrain(eye, dir, 60.0f, hit, occ)) occ = 1e30f;
    return forage_.aim_strike(eye, dir, hand, reach, occ, game_time_, out);
}

GameWorld::AimedDig GameWorld::dig_aimed(const float from[3], const float dir[3], float reach, float radius,
                                       bool fill) {
    const auto start = std::chrono::steady_clock::now();
    AimedDig r = dig_target(from, dir, reach, fill);
    if (r.hit) {
        const size_t before = edits_.edited_voxels();
        r.dug = dig(r.centre[0], r.centre[1], r.centre[2], radius, fill ? 4.0f : -4.0f, 1);
        // Newly owned points only: a re-dig of the same spot writes none.
        r.voxels = edits_.edited_voxels() - before;
    }
    r.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return r;
}

namespace {
// THE DEPTH SEARCH'S OFFSETS, on a grid that coarsens with distance, which
// is the "spirit" of a depth limit and not a survey: every 0.5 m lattice
// point within 2 m of the dug point (exact, where a hole meets the
// surface), every other one (1 m) out to 4 m, every third (1.5 m) beyond.
// A coarse grid finds air up to a stride minus a lattice step further
// off than it is, so each coarse offset counts as its distance less HALF
// that -- 0.25 m on the 1 m grid, 0.5 m on the 1.5 m one -- which centres
// the error: a floor lands within half a metre of a pick's limit, either
// way. (Less a whole half-stride let the copper pick's floor 0.92 m past
// its 8 m.) Sorted by that count, nearest first, so a point beside the
// original surface stops on the first ring. ~1,000 field samples to
// refuse at 8 m on one core, where every 0.5 m point out to 7.5 m was ~14
// thousand.
struct DepthOffset { int8_t x, y, z; float d; };
const std::vector<DepthOffset>& depth_offsets() {
    static const std::vector<DepthOffset> table = [] {
        std::vector<DepthOffset> t;
        const int n = int(std::ceil(kOriginalDepthMax / kEditVoxel));
        for (int z = -n; z <= n; ++z)
            for (int y = -n; y <= n; ++y)
                for (int x = -n; x <= n; ++x) {
                    const float r = std::sqrt(float(x * x + y * y + z * z)) * kEditVoxel;
                    if (r > kOriginalDepthMax + 1e-4f) continue;
                    // The tier this distance is in, its stride in lattice
                    // units, and the shell it starts at.
                    int stride = 1;
                    float lo = 0.0f;
                    if (r > 4.0f + 1e-4f) { stride = 3; lo = 4.0f; }
                    else if (r > 2.0f + 1e-4f) { stride = 2; lo = 2.0f; }
                    if (x % stride || y % stride || z % stride) continue;
                    const float d = (std::max)(r - 0.5f * float(stride - 1) * kEditVoxel, lo);
                    t.push_back(DepthOffset{int8_t(x), int8_t(y), int8_t(z), d});
                }
        std::stable_sort(t.begin(), t.end(), [](const DepthOffset& a, const DepthOffset& b) { return a.d < b.d; });
        return t;
    }();
    return table;
}
}  // namespace

float GameWorld::original_depth(const float centre[3], float limit) const {
    const int cx = int(std::lround(centre[0] / kEditVoxel));
    const int cy = int(std::lround(centre[1] / kEditVoxel));
    const int cz = int(std::lround(centre[2] / kEditVoxel));
    limit = (std::min)(limit, kOriginalDepthMax);
    // REMEMBERED by lattice point: the generated field never changes, so a
    // depth found is found for good, and a point refused within one limit
    // is refused within any smaller one. A player swinging at the floor of
    // a finished pit asks the same few points again and again.
    const uint64_t key = (uint64_t(uint32_t(cx)) & 0x1FFFFFull) | ((uint64_t(uint32_t(cy)) & 0x1FFFFFull) << 21) |
                         ((uint64_t(uint32_t(cz)) & 0x1FFFFFull) << 42);
    {
        const auto it = depth_memo_.find(key);
        if (it != depth_memo_.end()) {
            if (it->second.found) {
                if (it->second.depth <= limit + 1e-4f) return it->second.depth;
                return limit + kEditVoxel;
            }
            if (it->second.depth >= limit - 1e-4f) return limit + kEditVoxel;
        }
    }
    if (depth_memo_.size() > 8192) depth_memo_.clear();
    const float got = original_depth_search(cx, cy, cz, limit);
    DepthMemo m;
    m.found = got <= limit + 1e-4f;
    m.depth = m.found ? got : limit;
    depth_memo_[key] = m;
    return got;
}

float GameWorld::original_depth_search(int cx, int cy, int cz, float limit) const {
    for (const DepthOffset& o : depth_offsets()) {
        if (o.d > limit + 1e-4f) break;
        const float d = ground_.density(float(cx + o.x) * kEditVoxel, float(cy + o.y) * kEditVoxel,
                                       float(cz + o.z) * kEditVoxel, kEditVoxel);
        if (d <= 0.0f) return o.d;
    }
    return limit + kEditVoxel;
}

GameWorld::AimedDig GameWorld::dig_target(const float from[3], const float dir[3], float reach, bool fill) const {
    AimedDig r;
    if (aim_terrain(from, dir, reach, r.hit_pos, r.dist)) {
        r.hit = true;
        // Half a voxel past the surface along the ray, then the nearest of
        // that cell's eight corners which is rock. Centring on the hit itself
        // put the smallest dig's one lattice point in the air above about
        // half the time, and it removed nothing. A FILL steps the other way,
        // half a voxel SHORT of the surface, and wants the nearest air
        // corner: rock laid on the face rather than inside it.
        const float step = fill ? -0.5f * kEditVoxel : 0.5f * kEditVoxel;
        float p[3];
        for (int k = 0; k < 3; ++k) p[k] = r.hit_pos[k] + dir[k] * step;
        const int x0 = int(std::floor(p[0] / kEditVoxel));
        const int y0 = int(std::floor(p[1] / kEditVoxel));
        const int z0 = int(std::floor(p[2] / kEditVoxel));
        float best = 1e30f, any_best = 1e30f;
        int bx = x0, by = y0, bz = z0, ax = x0, ay = y0, az = z0;
        for (int c = 0; c < 8; ++c) {
            const int vx = x0 + (c & 1), vy = y0 + ((c >> 1) & 1), vz = z0 + ((c >> 2) & 1);
            const float dx = float(vx) * kEditVoxel - p[0], dy = float(vy) * kEditVoxel - p[1],
                        dz = float(vz) * kEditVoxel - p[2];
            const float q = dx * dx + dy * dy + dz * dz;
            if (q < any_best) { any_best = q; ax = vx; ay = vy; az = vz; }
            const float d = lattice_density(edits_, ground_, vx, vy, vz);
            // A point at EXACTLY zero is ON the surface, and counts as rock
            // to a dig: a dig writes its neighbours along an axis as d - r =
            // 0, so the floor of every hole sits on such a point, and a
            // re-dig that wanted d > 0 skipped it and took the one past --
            // a metre a swing down a shaft, never half a metre.
            if (q < best && (fill ? d <= 0.0f : d >= 0.0f)) {
                best = q; bx = vx; by = vy; bz = vz;
            }
        }
        if (best > 1e29f) { bx = ax; by = ay; bz = az; }
        r.centre[0] = float(bx) * kEditVoxel;
        r.centre[1] = float(by) * kEditVoxel;
        r.centre[2] = float(bz) * kEditVoxel;
    }
    return r;
}

// --- what stood on ground that was dug away ------------------------------------------

void GameWorld::settle_on_ground(float time, bool settle) {
    const float dt = (sink_time_ < 0.0f || settle) ? 0.0f : (std::min)(0.1f, (std::max)(0.0f, time - sink_time_));
    sink_time_ = time;
    if (edits_.brick_count() == 0 && tree_sink_.empty() && rock_sink_.empty()) { tree_field_.clear_fresh(); return; }

    // Which trees stand on dug ground, and where that ground is now: on an
    // edit, and when tiles arrive (a tree streamed in over an old hole).
    // Only a tree whose trunk column an edit reaches within 1.5 m of its
    // base is marched, and only once per edit generation.
    const uint64_t gen = edits_.generation();
    if (gen != sink_gen_seen_ || tree_field_.version() != sink_field_seen_) {
        // Every tree after an edit; after a tile has landed, that tile's: the
        // rest were asked at this generation already. And of those, only in the
        // 64 m squares with an edit or a settled tree in them.
        const bool all = gen != sink_gen_seen_;
        sink_gen_seen_ = gen;
        const std::vector<worldgen::TreeInstance>& st = all ? tree_field_.standing() : tree_field_.fresh();
        std::unordered_set<uint64_t> sunk;
        auto square = [](float x, float z, int& a, int& b) { a = int(std::floor(x / 64.0f)); b = int(std::floor(z / 64.0f)); };
        for (const auto& k : tree_sink_) {
            int a, b;
            square(k.second.x, k.second.z, a, b);
            sunk.insert((uint64_t(uint32_t(a)) << 32) | uint32_t(b));
        }
        int la = INT32_MIN, lb = INT32_MIN;
        bool look = false;
        for (size_t i = 0; i < st.size(); ++i) {
            const worldgen::TreeInstance& t = st[i];
            int a, b;
            square(t.x, t.z, a, b);
            if (a != la || b != lb) {
                la = a; lb = b;
                look = edits_.edited_near(t.x, t.z) || sunk.count((uint64_t(uint32_t(a)) << 32) | uint32_t(b)) != 0;
            }
            if (!look) continue;
            std::unordered_map<uint32_t, TreeSink>::iterator e = tree_sink_.find(t.id);
            if (e != tree_sink_.end() && e->second.gen == gen) continue;
            const float orig = e != tree_sink_.end() ? e->second.orig : t.y;
            float top = -1e30f;
            const bool touched =
                edits_.column_top(int(std::floor(t.x / kEditVoxel)), int(std::floor(t.z / kEditVoxel)), top) &&
                top >= orig - 1.5f;
            if (!touched && e == tree_sink_.end()) continue;
            float target = touched ? ground_below(t.x, t.z, orig) : orig;
            if (target > orig - 0.1f) target = orig;   // the field at 0.5 m against layer 8's: centimetres
            if (e == tree_sink_.end()) {
                if (target >= orig) continue;
                TreeSink k;
                k.orig = orig; k.y = orig;
                k.x = t.x; k.z = t.z;
                e = tree_sink_.insert(std::make_pair(t.id, k)).first;
            }
            e->second.target = target;
            e->second.gen = gen;
            // Ground that came back (a load) lifts the tree at once.
            if (target > e->second.y) { e->second.y = target; e->second.v = 0.0f; tree_field_.set_base(t.id, target); }
        }
    }

    // Fall: from rest, under gravity, straight down.
    for (std::unordered_map<uint32_t, TreeSink>::iterator it = tree_sink_.begin(); it != tree_sink_.end();) {
        TreeSink& k = it->second;
        if (k.y > k.target) {
            if (settle) k.y = k.target;
            else {
                k.v += 9.81f * dt;
                k.y -= k.v * dt;
            }
            if (k.y <= k.target) { k.y = k.target; k.v = 0.0f; }
            tree_field_.set_base(it->first, k.y);
        }
        if (k.target >= k.orig && k.y >= k.orig) {
            tree_field_.clear_base(it->first);
            it = tree_sink_.erase(it);
        } else {
            ++it;
        }
    }
    tree_field_.clear_fresh();
    tree_field_.commit_bases();
    sink_field_seen_ = tree_field_.version();
    if (rocks_on_) settle_rocks(dt, settle);
}

void GameWorld::settle_rocks(float dt, bool settle) {
    if (edits_.brick_count() == 0 && rock_sink_.empty()) return;
    const uint64_t gen = edits_.generation();
    if (gen != rock_gen_seen_ || rock_field_.version() != rock_field_seen_) {
        if (gen != rock_gen_seen_) rock_still_.clear();
        rock_gen_seen_ = gen;
        for (const worldgen::RockInstance& r : rock_field_.rocks()) {
            std::unordered_map<uint64_t, RockSink>::iterator e = rock_sink_.find(r.id);
            if (e != rock_sink_.end() && e->second.gen == gen) continue;
            const float drop_now = e != rock_sink_.end() ? e->second.drop : 0.0f;
            const float g0 = r.ground + drop_now;   // the generated ground at its middle
            // Its footprint: the middle and eight points on a ring at a third
            // of its size. Touched if an edit reaches any of them near the ground.
            const float ring = 0.33f * r.size;
            if (e == rock_sink_.end()) {
                // No edit in the squares its footprint reaches, or asked at this
                // generation and found to stand: 18 marches of the field not made
                // again for every tile that lands anywhere.
                if (!edits_.edited_near(r.x - ring, r.z - ring) && !edits_.edited_near(r.x + ring, r.z - ring) &&
                    !edits_.edited_near(r.x - ring, r.z + ring) && !edits_.edited_near(r.x + ring, r.z + ring))
                    continue;
                if (rock_still_.count(r.id)) continue;
            }
            float px[9], pz[9];
            px[0] = r.x; pz[0] = r.z;
            for (int k = 0; k < 8; ++k) {
                const float a = 0.785398f * float(k);
                px[1 + k] = r.x + ring * std::cos(a);
                pz[1 + k] = r.z + ring * std::sin(a);
            }
            bool touched = false;
            for (int k = 0; k < 9 && !touched; ++k) {
                float top;
                touched = edits_.column_top(int(std::floor(px[k] / kEditVoxel)), int(std::floor(pz[k] / kEditVoxel)), top) &&
                          top >= g0 - 1.5f - r.size;
            }
            if (!touched && e == rock_sink_.end()) { rock_still_.insert(r.id); continue; }
            float target = 0.0f;
            if (touched) {
                target = 1e30f;
                const float from = g0 + r.size + 1.0f;
                for (int k = 0; k < 9 && target > 0.0f; ++k) {
                    const float before = ground_below(px[k], pz[k], from, false);
                    const float after = ground_below(px[k], pz[k], from, true);
                    target = (std::min)(target, (std::max)(0.0f, before - after));
                }
                if (target < 0.1f) target = 0.0f;
            }
            if (e == rock_sink_.end()) {
                if (target <= 0.0f) { rock_still_.insert(r.id); continue; }
                e = rock_sink_.insert(std::make_pair(r.id, RockSink())).first;
            }
            e->second.target = target;
            e->second.gen = gen;
            if (target < e->second.drop) {   // ground came back (a load): up at once
                e->second.drop = target; e->second.v = 0.0f;
                rock_field_.set_drop(r.id, target);
            }
        }
    }
    for (std::unordered_map<uint64_t, RockSink>::iterator it = rock_sink_.begin(); it != rock_sink_.end();) {
        RockSink& k = it->second;
        if (k.drop < k.target) {
            if (settle) k.drop = k.target;
            else { k.v += 9.81f * dt; k.drop += k.v * dt; }
            if (k.drop >= k.target) { k.drop = k.target; k.v = 0.0f; }
            rock_field_.set_drop(it->first, k.drop);
        }
        if (k.target <= 0.0f && k.drop <= 0.0f) {
            rock_field_.clear_drop(it->first);
            it = rock_sink_.erase(it);
        } else {
            ++it;
        }
    }
    rock_field_.commit_drops();
    rock_field_seen_ = rock_field_.version();
}

}  // namespace engine
