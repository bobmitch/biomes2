// What there is to stand on and walk into where there is no renderer to read it
// back from (docs/adr-036-multiplayer.md, "What is hard" 1): the ground round
// everyone, built from the field and the digs on workers (ground_tile.h), and
// the rocks on it, all put into a PhysicsWorld. The trunks are felling's.
#ifndef ENGINE_SERVER_GROUND_WORLD_H
#define ENGINE_SERVER_GROUND_WORLD_H

#include "engine/server/ground_tile.h"
#include "engine/world/prop_shapes.h"

#include <array>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace engine {
class GameWorld;
class PhysicsWorld;
namespace server {

class GroundWorld {
public:
    using Points = std::vector<std::array<float, 3> >;
    // Ground is kept this far out from everyone, rocks as far as the
    // game keeps them: a creature has a body to 38 m.
    static constexpr float kReach = 48.0f, kProps = 40.0f;

    ~GroundWorld() { shutdown(); }
    // Its chunks go by numbers in this layer: apart from a mesher's, where there is one too.
    void set_layer(int y) { layer_ = y; }
    void init(GameWorld* world, PhysicsWorld* physics, const PropShapes* shapes, const RockMeshes& rocks, int threads);
    void shutdown();
    // `wait` blocks until everything within reach is in.
    void update(const Points& round, bool wait = false);
    void invalidate(const float lo[3], const float hi[3]);   // dug
    bool has(float x, float z) const;                        // collided with there

    struct Stats { size_t tiles = 0, waiting = 0, rocks = 0; long long built = 0; double ms = 0.0; };
    const Stats& stats() const { return stats_; }

private:
    struct Key {
        int x = 0, z = 0;
        bool operator==(const Key& o) const { return x == o.x && z == o.z; }
    };
    struct KeyHash {
        size_t operator()(const Key& k) const { return std::hash<long long>()((static_cast<long long>(k.x) << 32) ^ (k.z & 0xFFFFFFFFll)); }
    };
    struct Tile { uint64_t want = 1, have = 0; bool pending = false; uint32_t mesh = 0; };
    struct Job { Key key; uint64_t gen = 0; GroundInput in; };
    struct Result { Key key; uint64_t gen = 0; GroundTile out; };
    void worker();
    void take();
    void drop(const Key& k, Tile& t);
    void props(const Points& round);

    int layer_ = 0;
    GameWorld* world_ = nullptr;
    PhysicsWorld* physics_ = nullptr;
    const PropShapes* shapes_ = nullptr;
    std::unordered_map<Key, Tile, KeyHash> tiles_;

    struct Prop { uint32_t body = 0; float y = 0.0f, size = 0.0f; bool seen = false; };
    std::unordered_map<uint64_t, Prop> rocks_;
    std::vector<int> rock_mesh_;
    Points props_at_;
    unsigned long long rocks_v_ = ~0ull;
    Stats stats_;

    std::mutex mu_;
    std::condition_variable cv_, done_;
    std::deque<Job> jobs_;
    std::vector<Result> results_;
    std::vector<std::thread> threads_;
    bool stop_ = false;
};

}  // namespace server
}  // namespace engine

#endif
