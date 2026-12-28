#include "engine/server/ground_world.h"

#include "engine/physics/physics_world.h"
#include "engine/world/game_world.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <memory>

namespace engine {
namespace server {

void GroundWorld::init(GameWorld* world, PhysicsWorld* physics, const PropShapes* shapes, const RockMeshes& rocks, int threads) {
    world_ = world;
    physics_ = physics;
    shapes_ = shapes;
    for (size_t m = 0; m < rocks.models.size(); ++m) {
        std::vector<float> v;
        std::vector<unsigned> idx;
        rock_collision_mesh(rocks, m, v, idx);
        rock_mesh_.push_back(physics->add_prop_mesh(v.data(), unsigned(v.size() / 3), idx.data(), unsigned(idx.size())));
    }
    for (int i = 0; i < threads; ++i) threads_.emplace_back([this] { worker(); });
}

void GroundWorld::shutdown() {
    {
        std::lock_guard<std::mutex> l(mu_);
        stop_ = true;
        jobs_.clear();
    }
    cv_.notify_all();
    for (std::thread& t : threads_) t.join();
    threads_.clear();
}

void GroundWorld::worker() {
    for (;;) {
        Job j;
        {
            std::unique_lock<std::mutex> l(mu_);
            cv_.wait(l, [this] { return stop_ || !jobs_.empty(); });
            if (stop_) return;
            j = std::move(jobs_.front());
            jobs_.pop_front();
        }
        Result r;
        r.key = j.key;
        r.gen = j.gen;
        const SeedGround& g = world_->ground();
        build_ground(g.world(), g.params(), g.table(), j.in, r.out);
        {
            std::lock_guard<std::mutex> l(mu_);
            results_.push_back(std::move(r));
        }
        done_.notify_all();
    }
}

void GroundWorld::drop(const Key& k, Tile& t) {
    if (t.mesh) physics_->remove_body(t.mesh);
    else if (t.have) physics_->remove_chunk({k.x, 0, k.z, 0});
    t.mesh = 0;
}

void GroundWorld::take() {
    std::vector<Result> got;
    {
        std::lock_guard<std::mutex> l(mu_);
        got.swap(results_);
    }
    for (Result& r : got) {
        const auto it = tiles_.find(r.key);
        if (it == tiles_.end()) continue;               // left behind meanwhile
        Tile& t = it->second;
        t.pending = false;
        ++stats_.built;
        stats_.ms += r.out.ms;
        if (r.gen != t.want) continue;                  // dug again: another is asked for
        // The old ground stays until the new is here: nobody falls through a dig.
        drop(r.key, t);
        if (r.out.mesh) {
            t.mesh = physics_->add_static_mesh(r.out.verts.data(), unsigned(r.out.verts.size() / 3), r.out.tris.data(),
                                               unsigned(r.out.tris.size()));
        } else {
            const float at[3] = {float(r.key.x) * kGroundTile, 0.0f, float(r.key.z) * kGroundTile};
            physics_->set_chunk({r.key.x, 0, r.key.z, 0}, at, kEditVoxel, r.out.heights.data());
        }
        t.have = r.gen;
    }
}

void GroundWorld::update(const Points& round, bool wait) {
    // Far from everyone, with a tile's slack so a pace either way builds nothing.
    auto off = [&](const Key& k) {
        float best = 1e30f;
        for (const std::array<float, 3>& p : round) {
            const float x0 = float(k.x) * kGroundTile, z0 = float(k.z) * kGroundTile;
            const float dx = (std::max)(0.0f, (std::max)(x0 - p[0], p[0] - x0 - kGroundTile));
            const float dz = (std::max)(0.0f, (std::max)(z0 - p[2], p[2] - z0 - kGroundTile));
            best = (std::min)(best, dx * dx + dz * dz);
        }
        return best;
    };
    for (auto it = tiles_.begin(); it != tiles_.end();) {
        const float far_off = kReach + kGroundTile;
        if (off(it->first) > far_off * far_off) { drop(it->first, it->second); it = tiles_.erase(it); }
        else ++it;
    }
    for (const std::array<float, 3>& p : round) {
        const int x0 = int(std::floor((p[0] - kReach) / kGroundTile)), x1 = int(std::floor((p[0] + kReach) / kGroundTile));
        const int z0 = int(std::floor((p[2] - kReach) / kGroundTile)), z1 = int(std::floor((p[2] + kReach) / kGroundTile));
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x)
                if (off({x, z}) < kReach * kReach) tiles_[{x, z}];
    }
    for (;;) {
        take();
        // What is wanted, nearest first; a few out at a time, so somebody who
        // turns round is not behind a queue of where they were going.
        std::vector<std::pair<float, Key> > want;
        size_t out = 0;
        for (const auto& t : tiles_) {
            if (t.second.pending) { ++out; continue; }
            if (t.second.have != t.second.want) want.push_back({off(t.first), t.first});
        }
        stats_.waiting = out + want.size();
        std::sort(want.begin(), want.end(), [](const std::pair<float, Key>& a, const std::pair<float, Key>& b) { return a.first < b.first; });
        const size_t most = threads_.size() * 2;
        for (size_t i = 0; i < want.size() && out < most; ++i, ++out) {
            const Key k = want[i].second;
            Tile& t = tiles_[k];
            Job j;
            j.key = k;
            j.gen = t.want;
            j.in.tx = k.x;
            j.in.tz = k.z;
            const float lo[3] = {float(k.x) * kGroundTile - 1.0f, -1e4f, float(k.z) * kGroundTile - 1.0f};
            const float hi[3] = {float(k.x + 1) * kGroundTile + 1.0f, 1e4f, float(k.z + 1) * kGroundTile + 1.0f};
            std::vector<BrickKey> keys;
            world_->edits().bricks_in_box(lo, hi, keys);
            for (const BrickKey& b : keys) j.in.bricks.push_back(std::make_pair(b, std::make_shared<Brick>(*world_->edits().find(b))));
            t.pending = true;
            { std::lock_guard<std::mutex> l(mu_); jobs_.push_back(std::move(j)); }
            cv_.notify_one();
        }
        if (!wait || stats_.waiting == 0) break;
        std::unique_lock<std::mutex> l(mu_);
        done_.wait(l, [this] { return !results_.empty(); });
    }
    stats_.tiles = tiles_.size();
    props(round);
}

void GroundWorld::invalidate(const float lo[3], const float hi[3]) {
    // A tile reads one row past its far edges.
    const float m = 2.0f * kEditVoxel;
    for (auto& t : tiles_) {
        const float x0 = float(t.first.x) * kGroundTile, z0 = float(t.first.z) * kGroundTile;
        if (hi[0] < x0 - m || lo[0] > x0 + kGroundTile + m || hi[2] < z0 - m || lo[2] > z0 + kGroundTile + m) continue;
        ++t.second.want;
    }
}

bool GroundWorld::has(float x, float z) const {
    const auto it = tiles_.find({int(std::floor(x / kGroundTile)), int(std::floor(z / kGroundTile))});
    return it != tiles_.end() && it->second.have != 0;
}

// Trunks and rocks, as TreeFelling and RockRenderer keep them round the player.
void GroundWorld::props(const Points& round) {
    const TreeField& tf = world_->tree_field();
    const RockField& rf = world_->rock_field();
    bool moved = round.size() != props_at_.size() || tf.version() != trees_v_ || rf.version() != rocks_v_;
    for (size_t i = 0; i < round.size() && !moved; ++i)
        moved = std::hypot(round[i][0] - props_at_[i][0], round[i][2] - props_at_[i][2]) > 3.0f;
    if (!moved) return;
    props_at_ = round;
    trees_v_ = tf.version();
    rocks_v_ = rf.version();
    auto in_reach = [&](float x, float z, float r) {
        for (const std::array<float, 3>& p : round)
            if ((x - p[0]) * (x - p[0]) + (z - p[2]) * (z - p[2]) < r * r) return true;
        return false;
    };
    // The one kept for this id if it still stands there; else room for a new one.
    auto keep = [&](std::unordered_map<uint64_t, Prop>& m, uint64_t id, float y, float size) -> Prop* {
        Prop& p = m[id];
        p.seen = true;
        if (p.body && std::fabs(p.y - y) < 0.01f && std::fabs(p.size - size) < 0.005f) return nullptr;
        if (p.body) physics_->remove_body(p.body);
        p.body = 0;
        p.y = y;
        p.size = size;
        return &p;
    };
    for (const worldgen::TreeInstance& t : tf.standing()) {
        if (!in_reach(t.x, t.z, kProps)) continue;
        float a[3], b[3], r = 0.0f;
        if (!trunk_capsule(t, shapes_->tree(t), shapes_->species[size_t(t.species)].nominal_height, a, b, r)) continue;
        if (Prop* p = keep(trunks_, t.id, t.y, t.height)) p->body = physics_->add_static_capsule(a, b, r);
    }
    for (const worldgen::RockInstance& r : rf.rocks()) {
        if (!in_reach(r.x, r.z, kProps + r.size)) continue;
        const int mesh = rock_mesh_[rock_model(shapes_->family(r.kind), r.variant)];
        if (mesh < 0) continue;
        if (Prop* p = keep(rocks_, r.id, r.y, r.size)) {
            float q[4];
            rock_rotation(r, q);
            const float at[3] = {r.x, r.y, r.z};
            p->body = physics_->add_static_prop(mesh, at, q, r.size);
        }
    }
    for (std::unordered_map<uint64_t, Prop>* m : {&trunks_, &rocks_})
        for (auto it = m->begin(); it != m->end();) {
            if (it->second.seen) { it->second.seen = false; ++it; continue; }
            if (it->second.body) physics_->remove_body(it->second.body);
            it = m->erase(it);
        }
    stats_.props = trunks_.size() + rocks_.size();
}

}  // namespace server
}  // namespace engine
