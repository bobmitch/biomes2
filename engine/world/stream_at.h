// Where tiles are kept in (ADR-036 phase 3): round every one of several points,
// each out to a reach of its own -- the camera as far as it draws, and everybody
// else as far as anything can touch them. TreeField and RockField share it.
#ifndef ENGINE_STREAM_AT_H
#define ENGINE_STREAM_AT_H

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>
#include <vector>

namespace engine {

struct StreamAt { float x = 0.0f, z = 0.0f, radius = 0.0f; };

class StreamSet {
public:
    // True if somebody is in another tile than last time, came, went, or
    // reaches further: what is wanted has changed.
    bool moved(const std::vector<StreamAt>& at, float tile_m) {
        std::vector<Cell> now;
        for (const StreamAt& a : at) now.push_back({int(std::floor(a.x / tile_m)), int(std::floor(a.z / tile_m)), a.radius});
        if (have_ && now == last_) return false;
        have_ = true;
        last_.swap(now);
        return true;
    }
    // The tiles in anybody's reach that `have(i, j)` does not have, nearest to
    // whoever wants it first.
    template <class Have>
    static std::vector<std::pair<int, int> > wanted(const std::vector<StreamAt>& at, float tile_m, const Have& have) {
        std::vector<std::pair<float, std::pair<int, int> > > order;
        for (const StreamAt& a : at) {
            const int cx = int(std::floor(a.x / tile_m)), cz = int(std::floor(a.z / tile_m));
            const int reach = int(std::ceil(a.radius / tile_m)) + 1;
            for (int j = cz - reach; j <= cz + reach; ++j)
                for (int i = cx - reach; i <= cx + reach; ++i) {
                    const float d = off(i, j, a, tile_m) - 0.7072f * tile_m;
                    if (d > a.radius || have(i, j)) continue;
                    order.push_back(std::make_pair(d, std::make_pair(i, j)));
                }
        }
        std::sort(order.begin(), order.end());
        std::vector<std::pair<int, int> > out;
        std::set<std::pair<int, int> > seen;          // in two people's reach: once, by the nearer
        for (const auto& o : order)
            if (at.size() < 2 || seen.insert(o.second).second) out.push_back(o.second);
        return out;
    }
    // A tile and a half past everybody's reach: far enough that turning round
    // does not make it again, near enough to bound the memory.
    static bool left_behind(const std::vector<StreamAt>& at, float tile_m, int i, int j) {
        for (const StreamAt& a : at)
            if (off(i, j, a, tile_m) <= a.radius + 1.5f * tile_m + 0.7072f * tile_m) return false;
        return true;
    }

private:
    struct Cell {
        int x, z;
        float radius;
        bool operator==(const Cell& o) const { return x == o.x && z == o.z && radius == o.radius; }
    };
    static float off(int i, int j, const StreamAt& a, float tile_m) {
        const float tx = (float(i) + 0.5f) * tile_m - a.x, tz = (float(j) + 0.5f) * tile_m - a.z;
        return std::sqrt(tx * tx + tz * tz);
    }
    std::vector<Cell> last_;
    bool have_ = false;
};

}  // namespace engine

#endif
