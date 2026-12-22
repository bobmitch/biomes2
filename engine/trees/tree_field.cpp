#include "engine/trees/tree_field.h"
#include "engine/field/world_gpu.h"

#include <windows.h>

#include <algorithm>
#include <cmath>

namespace engine {

void tree_standing_rotation(const worldgen::TreeInstance& t, float q[4]) {
    const float yaw = t.yaw01 * 6.2831853f;
    // Lean axis horizontal, at an angle of its own; up to 3 degrees.
    const float lean = t.lean01 * 0.052f;
    const float la = (t.lean01 * 7.0f - std::floor(t.lean01 * 7.0f)) * 6.2831853f;
    // q = q_lean * q_yaw, with q_yaw = (0, sy, 0, cy) and
    // q_lean = (lx, 0, lz, lw) about a horizontal axis.
    const float cy = std::cos(0.5f * yaw), sy = std::sin(0.5f * yaw);
    const float cl = std::cos(0.5f * lean), sl = std::sin(0.5f * lean);
    const float lx = std::cos(la) * sl, lz = std::sin(la) * sl, lw = cl;
    q[0] = lx * cy - lz * sy;
    q[1] = lw * sy;
    q[2] = lx * sy + lz * cy;
    q[3] = lw * cy;
}

// The ground's slope round a tree's base, from the 2.5D height a metre either
// way: about where the root flare meets the ground. The trunk stands on the
// real surface at its centre (layer 8's bisection); the flare reaches a metre
// or more out, and on a slope its downhill side and its roots came out of the
// ground. Presentation only -- the engine's, never the hash's.
static void slope_at(const WorldGpu* w, float x, float z, float out[2]) {
    const float d = 1.0f;
    const worldgen::WorldParams& wp = w->params();
    auto h = [&](float px, float pz) {
        return worldgen::terrain_height(w->world(), wp, w->table(), px, pz, std::sqrt(px * px + pz * pz) / wp.radius);
    };
    const float hx0 = h(x - d, z), hx1 = h(x + d, z), hz0 = h(x, z - d), hz1 = h(x, z + d);
    // Capped: past 1.5 the ground is a cliff the 2.5D height draws as a
    // step, and a flare bent that far would hang off it.
    const float cap = 1.5f;
    out[0] = (std::max)(-cap, (std::min)(cap, 0.5f * (hx1 - hx0) / d));
    out[1] = (std::max)(-cap, (std::min)(cap, 0.5f * (hz1 - hz0) / d));
}

void TreeField::ground_slope(uint32_t id, float x, float z, float out[2]) const {
    out[0] = out[1] = 0.0f;
    if (!world_ || bases_.count(id)) return;
    slope_at(world_, x, z, out);
}

TreeField::TreeField() {}
TreeField::~TreeField() { shutdown(); }

void TreeField::init(const WorldGpu* world, int threads) {
    world_ = world;
    stop_ = false;
    for (int i = 0; i < threads; ++i) threads_.push_back(std::thread(&TreeField::worker, this));
}

void TreeField::shutdown() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        stop_ = true;
    }
    cv_.notify_all();
    for (size_t i = 0; i < threads_.size(); ++i) threads_[i].join();
    threads_.clear();
}

size_t TreeField::tiles_queued() const {
    std::lock_guard<std::mutex> lk(mu_);
    return queue_.size() + in_flight_.size();
}

void TreeField::worker() {
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    for (;;) {
        TileKey k;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait(lk, [&] { return stop_ || !queue_.empty(); });
            if (stop_) return;
            k = queue_.front();
            queue_.pop_front();
            in_flight_.insert(k);
        }
        LARGE_INTEGER t0, t1;
        QueryPerformanceCounter(&t0);
        Tile t;
        const int n = kTreeTileCells;
        worldgen::trees_in_cells(world_->world(), world_->params(), world_->table(),
                                 k.x * n, k.z * n, k.x * n + n, k.z * n + n, t.trees);
        t.slope.resize(t.trees.size() * 2);
        for (size_t i = 0; i < t.trees.size(); ++i) slope_at(world_, t.trees[i].x, t.trees[i].z, &t.slope[2 * i]);
        t.rot.resize(t.trees.size() * 4);
        for (size_t i = 0; i < t.trees.size(); ++i) tree_standing_rotation(t.trees[i], &t.rot[4 * i]);
        QueryPerformanceCounter(&t1);
        {
            std::lock_guard<std::mutex> lk(mu_);
            in_flight_.erase(k);
            done_.push_back(std::make_pair(k, std::move(t)));
            gen_ms_total_ += 1000.0 * double(t1.QuadPart - t0.QuadPart) / double(freq.QuadPart);
            ++tiles_generated_;
        }
    }
}

bool TreeField::update(float x, float z, float radius) {
    if (!world_) return false;
    const float tile_m = kTreeTileCells * world_->table().trees.cell;
    const int cx = int(std::floor(x / tile_m)), cz = int(std::floor(z / tile_m));
    const int reach = int(std::ceil(radius / tile_m)) + 1;

    // Finished tiles.
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (size_t i = 0; i < done_.size(); ++i) {
            fresh_.insert(fresh_.end(), done_[i].second.trees.begin(), done_[i].second.trees.end());
            tiles_[done_[i].first] = std::move(done_[i].second);
            dirty_ = true;
        }
        done_.clear();
    }

    // Requeue when the camera crosses a tile or the radius changes: nearest
    // missing tiles first, so what is about to be looked at arrives first.
    if (cx != last_cx_ || cz != last_cz_ || radius != last_radius_) {
        last_cx_ = cx; last_cz_ = cz; last_radius_ = radius;
        std::vector<std::pair<float, TileKey> > want;
        for (int j = cz - reach; j <= cz + reach; ++j) {
            for (int i = cx - reach; i <= cx + reach; ++i) {
                const float tx = (i + 0.5f) * tile_m - x, tz = (j + 0.5f) * tile_m - z;
                const float d = std::sqrt(tx * tx + tz * tz) - 0.7072f * tile_m;
                if (d > radius) continue;
                TileKey k; k.x = i; k.z = j;
                if (tiles_.count(k)) continue;
                want.push_back(std::make_pair(d, k));
            }
        }
        std::sort(want.begin(), want.end(),
                  [](const std::pair<float, TileKey>& a, const std::pair<float, TileKey>& b) {
                      return a.first < b.first;
                  });
        {
            std::lock_guard<std::mutex> lk(mu_);
            queue_.clear();
            for (size_t i = 0; i < want.size(); ++i) {
                if (!in_flight_.count(want[i].second)) queue_.push_back(want[i].second);
            }
        }
        cv_.notify_all();

        // Drop tiles a tile and a half beyond the radius: far enough that
        // turning round does not regenerate them, near enough to bound memory.
        for (auto it = tiles_.begin(); it != tiles_.end();) {
            const float tx = (it->first.x + 0.5f) * tile_m - x, tz = (it->first.z + 0.5f) * tile_m - z;
            if (std::sqrt(tx * tx + tz * tz) > radius + 1.5f * tile_m + 0.7072f * tile_m) {
                it = tiles_.erase(it);
                dirty_ = true;
            } else {
                ++it;
            }
        }
    }

    {
        std::lock_guard<std::mutex> lk(mu_);
        settled_ = queue_.empty() && in_flight_.empty() && done_.empty();
    }

    if (dirty_) {
        rebuild();
        dirty_ = false;
        return true;
    }
    return false;
}

void TreeField::set_felled(uint32_t id, bool felled) {
    if (felled) felled_.insert(id); else felled_.erase(id);
    rebuild();
}

void TreeField::rebuild() {
    standing_.clear();
    standing_slope_.clear();
    standing_rot_.clear();
    // The tiles holding a felled or a settled tree are walked; every other
    // one -- nearly all of them -- is copied whole.
    std::unordered_set<TileKey, TileKeyHash> odd;
    auto tile_of = [](uint32_t id) {
        int i = 0, j = 0;
        worldgen::tree_cell(id, i, j);
        TileKey k;
        k.x = int(std::floor(float(i) / float(kTreeTileCells)));
        k.z = int(std::floor(float(j) / float(kTreeTileCells)));
        return k;
    };
    for (uint32_t id : felled_) odd.insert(tile_of(id));
    for (const auto& b : bases_) odd.insert(tile_of(b.first));
    for (auto it = tiles_.begin(); it != tiles_.end(); ++it) {
        const std::vector<worldgen::TreeInstance>& ts = it->second.trees;
        const std::vector<float>& sl = it->second.slope;
        const std::vector<float>& ro = it->second.rot;
        if (!odd.count(it->first)) {
            standing_.insert(standing_.end(), ts.begin(), ts.end());
            standing_slope_.insert(standing_slope_.end(), sl.begin(), sl.end());
            standing_rot_.insert(standing_rot_.end(), ro.begin(), ro.end());
            continue;
        }
        for (size_t i = 0; i < ts.size(); ++i) {
            if (felled_.count(ts[i].id)) continue;
            standing_.push_back(ts[i]);
            float gx = sl[2 * i], gz = sl[2 * i + 1];
            if (!bases_.empty()) {
                std::unordered_map<uint32_t, float>::const_iterator b = bases_.find(ts[i].id);
                if (b != bases_.end()) { standing_.back().y = b->second; gx = gz = 0.0f; }
            }
            standing_slope_.push_back(gx);
            standing_slope_.push_back(gz);
            standing_rot_.insert(standing_rot_.end(), &ro[4 * i], &ro[4 * i] + 4);
        }
    }
    bases_dirty_ = false;
    ++version_;
}

void TreeField::commit_bases() {
    if (!bases_dirty_) return;
    // A whole rebuild: a few thousand copies, only in frames a tree moved,
    // and a cleared override then falls back to the tile's own height.
    rebuild();
}

}  // namespace engine
