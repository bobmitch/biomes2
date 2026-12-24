#include "engine/build/cover.h"

#include "engine/build/build_bvh.h"

#include <algorithm>
#include <cmath>

namespace engine {
namespace build {

namespace {
const int kRound = 24;
// Off the lattice on purpose, so no two rays run up one seam.
const float kUp[5][2] = {{0.03f, 0.02f}, {0.37f, 0.11f}, {-0.33f, -0.13f}, {0.12f, -0.36f}, {-0.14f, 0.34f}};
const float kRoofShare = 0.8f;   // four of the five
}  // namespace

Cover CoverCheck::measure(const Structures& s, const CoverRule& r, const float foot[3], float top) const {
    const BuildBvh& bvh = s.gi_bvh();
    auto rock = [&](const float p[3], const float d[3], float reach, float step) {
        if (!solid_) return false;
        for (float t = step; t <= reach; t += step) {
            const float q[3] = {p[0] + d[0] * t, p[1] + d[1] * t, p[2] + d[2] * t};
            if (solid_(q)) return true;
        }
        return false;
    };
    Cover c;
    const float up[3] = {0.0f, 1.0f, 0.0f};
    int over = 0, stone = 0;
    for (const float* o : {kUp[0], kUp[1], kUp[2], kUp[3], kUp[4]}) {
        const float p[3] = {foot[0] + o[0], foot[1] + top + 0.05f, foot[2] + o[1]};
        if (bvh.occluded(p, up, r.reach_m)) ++over;
        else if (rock(p, up, r.reach_m, 0.25f)) { ++over; ++stone; }
    }
    c.roof = float(over) / 5.0f;
    c.roofed = c.roof >= kRoofShare - 1e-4f;
    // Two heights over the piece's own box and over a half wall, both under
    // the top of a 2 m one.
    const float h0 = (std::max)(1.1f, top + 0.1f), h1 = h0 + 0.5f;
    const float rock_reach = stone >= 4 ? r.reach_m : r.rock_m;
    int shut = 0;
    for (int k = 0; k < kRound; ++k) {
        const float a = (float(k) + 0.5f) * 6.2831853f / float(kRound);
        const float d[3] = {std::cos(a), 0.0f, std::sin(a)};
        const float lo[3] = {foot[0], foot[1] + h0, foot[2]}, hi[3] = {foot[0], foot[1] + h1, foot[2]};
        if (bvh.occluded(lo, d, r.reach_m) || bvh.occluded(hi, d, r.reach_m) || rock(hi, d, rock_reach, 0.5f))
            ++shut;
    }
    c.walls = float(shut) / float(kRound);
    c.walled = c.walls >= r.walls - 1e-4f;
    return c;
}

bool CoverCheck::fresh(const Structures& s, uint32_t id, uint64_t ground_gen) const {
    const auto it = memo_.find(id);
    return it != memo_.end() && it->second.gen == s.generation() && it->second.ground == ground_gen;
}

const Cover& CoverCheck::at(const Structures& s, const Placed& q, uint64_t ground_gen) {
    if (memo_.size() > 4096) memo_.clear();
    if (!fresh(s, q.id, ground_gen)) {
        Entry e;
        e.gen = s.generation();
        e.ground = ground_gen;
        e.c = measure(s, s.table()->cover(), q.pos, (*s.table())[q.type].hi[1]);
        memo_[q.id] = e;
    }
    return memo_[q.id].c;
}

}  // namespace build
}  // namespace engine
