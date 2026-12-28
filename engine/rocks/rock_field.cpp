#include "engine/rocks/rock_field.h"
#include "engine/world/seed_ground.h"

#include <algorithm>
#include <cmath>

namespace engine {

void rock_rotation(const worldgen::RockInstance& r, float q[4]) {
    const float yaw = r.yaw01 * 6.2831853f;
    const float tilt = r.tilt01 * 0.14f;
    const float ta = (r.tilt01 * 5.0f - std::floor(r.tilt01 * 5.0f)) * 6.2831853f;
    const float cy = std::cos(0.5f * yaw), sy = std::sin(0.5f * yaw);
    const float cl = std::cos(0.5f * tilt), sl = std::sin(0.5f * tilt);
    const float lx = std::cos(ta) * sl, lz = std::sin(ta) * sl, lw = cl;
    q[0] = lx * cy - lz * sy;
    q[1] = lw * sy;
    q[2] = lx * sy + lz * cy;
    q[3] = lw * cy;
}

RockField::RockField() {}
RockField::~RockField() { shutdown(); }

// A tile is kRockTileCells of the FINEST kind's grid, whichever row that is.
// Every other kind has a coarser grid, so its cells are owned by origin
// rather than tiled (see worker).
float RockField::tile_m() const {
    const worldgen::RockTable& rt = world_->table().rocks;
    float c = 0.0f;
    for (size_t i = 0; i < rt.kinds.size(); ++i)
        if (c <= 0.0f || rt.kinds[i].cell < c) c = rt.kinds[i].cell;
    return kRockTileCells * (c > 0.0f ? c : 8.0f);
}

void RockField::init(const SeedGround* world, int threads) {
    world_ = world;
    stop_ = false;
    if (!world_->table().rocks.present) return;   // no layer 9, no workers
    for (int i = 0; i < threads; ++i) threads_.push_back(std::thread(&RockField::worker, this));
}

void RockField::shutdown() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        stop_ = true;
    }
    cv_.notify_all();
    for (size_t i = 0; i < threads_.size(); ++i) threads_[i].join();
    threads_.clear();
}

void RockField::worker() {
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
        Tile t;
        const worldgen::RockTable& rt = world_->table().rocks;
        // ONE rule for every kind: a cell belongs to the tile its ORIGIN
        // (i * cell) lies in, so exactly one tile owns each. For the finest
        // kind, whose cells tile the tile exactly, that is the old cell-range
        // loop written another way -- so the special case is gone rather than
        // repeated per kind.
        const float tm = tile_m();
        const float x0 = k.x * tm, x1 = x0 + tm, z0 = k.z * tm, z1 = z0 + tm;
        for (size_t ki = 0; ki < rt.kinds.size(); ++ki) {
            const float oc = rt.kinds[ki].cell;
            const int oi0 = int(std::ceil(x0 / oc)), oi1 = int(std::ceil(x1 / oc));
            const int oj0 = int(std::ceil(z0 / oc)), oj1 = int(std::ceil(z1 / oc));
            if (oi1 > oi0 && oj1 > oj0)
                worldgen::rocks_in_cells(world_->world(), world_->params(), world_->table(),
                                         int(ki), oi0, oj0, oi1, oj1, t.rocks);
        }
        {
            std::lock_guard<std::mutex> lk(mu_);
            in_flight_.erase(k);
            done_.push_back(std::make_pair(k, std::move(t)));
        }
    }
}

bool RockField::update(float x, float z, float radius) {
    if (!world_ || !world_->table().rocks.present) return false;
    const float tm = tile_m();
    const int cx = int(std::floor(x / tm)), cz = int(std::floor(z / tm));
    const int reach = int(std::ceil(radius / tm)) + 1;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (size_t i = 0; i < done_.size(); ++i) {
            tiles_[done_[i].first] = std::move(done_[i].second);
            dirty_ = true;
        }
        done_.clear();
    }
    if (cx != last_cx_ || cz != last_cz_ || radius != last_radius_) {
        last_cx_ = cx; last_cz_ = cz; last_radius_ = radius;
        std::vector<std::pair<float, TileKey> > want;
        for (int j = cz - reach; j <= cz + reach; ++j) {
            for (int i = cx - reach; i <= cx + reach; ++i) {
                const float tx = (i + 0.5f) * tm - x, tz = (j + 0.5f) * tm - z;
                const float d = std::sqrt(tx * tx + tz * tz) - 0.7072f * tm;
                if (d > radius) continue;
                TileKey k; k.x = i; k.z = j;
                if (tiles_.count(k)) continue;
                want.push_back(std::make_pair(d, k));
            }
        }
        std::sort(want.begin(), want.end(),
                  [](const std::pair<float, TileKey>& a, const std::pair<float, TileKey>& b) { return a.first < b.first; });
        {
            std::lock_guard<std::mutex> lk(mu_);
            queue_.clear();
            for (size_t i = 0; i < want.size(); ++i)
                if (!in_flight_.count(want[i].second)) queue_.push_back(want[i].second);
        }
        cv_.notify_all();
        for (auto it = tiles_.begin(); it != tiles_.end();) {
            const float tx = (it->first.x + 0.5f) * tm - x, tz = (it->first.z + 0.5f) * tm - z;
            if (std::sqrt(tx * tx + tz * tz) > radius + 1.5f * tm + 0.7072f * tm) {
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

void RockField::rebuild() {
    rocks_.clear();
    for (auto it = tiles_.begin(); it != tiles_.end(); ++it)
        rocks_.insert(rocks_.end(), it->second.rocks.begin(), it->second.rocks.end());
    if (!drops_.empty()) {
        for (worldgen::RockInstance& r : rocks_) {
            std::unordered_map<uint64_t, float>::const_iterator d = drops_.find(r.id);
            if (d != drops_.end()) { r.y -= d->second; r.ground -= d->second; }
        }
    }
    if (!mined_.empty()) {
        const worldgen::RockTable& rt = world_->table().rocks;
        size_t w = 0;
        for (size_t i = 0; i < rocks_.size(); ++i) {
            worldgen::RockInstance r = rocks_[i];
            std::unordered_map<uint64_t, float>::const_iterator m = mined_.find(r.id);
            if (m != mined_.end()) {
                if (m->second <= 0.0f) continue;    // mined out
                // Smaller, about the point where it meets the ground at its
                // middle, so what stands out of the ground shrinks with it
                // and stays out. It was kept `sink` x size under the
                // footprint's LOWEST ground, and on a slope that put a squat
                // node's top under the uphill ground by half size: a 2 m
                // copper node on v51's seed 0 went under at 1.08 m with a
                // chunk still in it, and no pick could reach it again.
                (void)rt;
                const float s = mined_scale(m->second);
                r.y = r.ground - (r.ground - r.y) * s;
                r.size = r.size * s;
            }
            rocks_[w++] = r;
        }
        rocks_.resize(w);
    }
    drops_dirty_ = false;
    ++version_;
}

}  // namespace engine
