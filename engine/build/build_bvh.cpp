#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/build/build_bvh.h"
#include "engine/render/build_gi.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace engine {
namespace build {

namespace {

// Twelve bins is the usual number: enough that the split lands within a
// per cent of the sweep's own optimum, few enough that one pass over the
// range fills them.
const int kBins = 12;

struct Bounds {
    float lo[3] = {1e30f, 1e30f, 1e30f};
    float hi[3] = {-1e30f, -1e30f, -1e30f};
    void add(const float l[3], const float h[3]) {
        for (int k = 0; k < 3; ++k) {
            lo[k] = (std::min)(lo[k], l[k]);
            hi[k] = (std::max)(hi[k], h[k]);
        }
    }
    void add_point(const float p[3]) { add(p, p); }
    float area() const {
        const float dx = hi[0] - lo[0], dy = hi[1] - lo[1], dz = hi[2] - lo[2];
        if (dx < 0.0f) return 0.0f;
        return 2.0f * (dx * dy + dy * dz + dz * dx);
    }
};

}  // namespace

// THE WORLD AABB OF AN ORIENTED BOX. Every pose is a yaw and, for a roof
// only, a pitch about the piece's own x (ADR-010 decision 11), so the box's
// three axes in the world are (cs, 0, sn), the pitched y, and the pitched z.
// The AABB's half extent on an axis is the sum of |h_k * axis_k| -- the
// standard OBB bound, written out because build_gi.h's own transforms go
// the other way (world into the box).
static void box_world_aabb(const Structures::Box& b, float lo[3], float hi[3]) {
    const float cs = b.cs, sn = b.sn, cp = b.cp, sp = b.sn_p;
    // The piece's own axes in the world: x is the yaw, then y and z are
    // turned by the pitch about it (bg_pitch_out).
    const float ax[3] = {cs, 0.0f, sn};
    float ay[3], az[3];
    {
        // The local y and z axes, back out of the pitch and then out of the
        // yaw: in the yawed frame y is (0, cp, -sp) and z is (0, sp, cp),
        // and the yawed z axis is (-sn, 0, cs) in the world.
        float y1, z1, y2, z2;
        bg_pitch_out(1.0f, 0.0f, cp, sp, y1, z1);
        bg_pitch_out(0.0f, 1.0f, cp, sp, y2, z2);
        ay[0] = -z1 * sn; ay[1] = y1; ay[2] = z1 * cs;
        az[0] = -z2 * sn; az[1] = y2; az[2] = z2 * cs;
    }
    for (int k = 0; k < 3; ++k) {
        const float e = std::fabs(b.h[0] * ax[k]) + std::fabs(b.h[1] * ay[k]) +
                        std::fabs(b.h[2] * az[k]);
        lo[k] = b.c[k] - e;
        hi[k] = b.c[k] + e;
    }
}

void BuildBvh::rebuild(const Structures& s, bool force) {
    if (!force && !stale(s)) return;
    const std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    src_ = &s;
    gen_ = s.generation();
    overflow_ = 0;
    leaves_ = 0;
    depth_ = 0;
    box_.clear();
    node_.clear();
    lo_.clear();
    hi_.clear();
    cen_.clear();
    Structures::Box parts[Structures::kMaxParts];
    for (const Placed& q : s.pieces()) {
        const size_t n = s.piece_boxes(q, parts);
        for (size_t i = 0; i < n; ++i) {
            if (box_.size() >= kMaxBoxes) { ++overflow_; continue; }
            box_.push_back(parts[i]);
        }
    }
    if (box_.empty()) {
        build_ms_ = 0.0;
        return;
    }
    const size_t n = box_.size();
    lo_.resize(n * 3);
    hi_.resize(n * 3);
    cen_.resize(n * 3);
    for (size_t i = 0; i < n; ++i) {
        float l[3], h[3];
        box_world_aabb(box_[i], l, h);
        for (int k = 0; k < 3; ++k) {
            lo_[i * 3 + k] = l[k];
            hi_[i * 3 + k] = h[k];
            cen_[i * 3 + k] = 0.5f * (l[k] + h[k]);
        }
    }
    order_.resize(n);
    for (size_t i = 0; i < n; ++i) order_[i] = uint32_t(i);
    node_.reserve(2 * (n / kBvhLeaf + 1));
    esc_.clear();
    build_range(order_, 0, n, 0);
    // THE ESCAPE INDEX, folded in. A node's escape is the next node in DFS
    // order AFTER its whole subtree, which is exactly where the array stood
    // when that subtree finished; a subtree that finished at the very end
    // has nowhere to go and ends the walk.
    for (size_t i = 0; i < node_.size(); ++i) {
        const uint32_t e = esc_[i] >= node_.size() ? kBvhEnd : uint32_t(esc_[i]);
        node_[i].meta = (node_[i].meta & 0xFFu) | (e << 8);
    }
    // And the boxes into leaf order, so a leaf is a contiguous run.
    {
        std::vector<Structures::Box> b2(n);
        std::vector<float> l2(n * 3), h2(n * 3);
        for (size_t i = 0; i < n; ++i) {
            b2[i] = box_[order_[i]];
            for (int k = 0; k < 3; ++k) {
                l2[i * 3 + k] = lo_[order_[i] * 3 + k];
                h2[i * 3 + k] = hi_[order_[i] * 3 + k];
            }
        }
        box_.swap(b2);
        lo_.swap(l2);
        hi_.swap(h2);
    }
    cen_.clear();
    cen_.shrink_to_fit();
    const std::chrono::steady_clock::time_point t1 = std::chrono::steady_clock::now();
    build_ms_ = std::chrono::duration<double, std::milli>(t1 - t0).count();
}

// ONE RANGE OF `idx`, BINNED SAH. A leaf when the range is small enough;
// otherwise the widest axis of the CENTROID bounds is binned twelve ways,
// the sweep picks the split, and a degenerate one (every centroid in a bin)
// falls back to the median so the depth is still bounded by log2(n).
size_t BuildBvh::build_range(std::vector<uint32_t>& idx, size_t first, size_t count, int depth) {
    const size_t me = node_.size();
    node_.push_back(BvhNode());
    esc_.push_back(0);
    depth_ = (std::max)(depth_, depth);
    Bounds b;
    for (size_t i = 0; i < count; ++i) {
        const uint32_t k = idx[first + i];
        b.add(&lo_[k * 3], &hi_[k * 3]);
    }
    for (int k = 0; k < 3; ++k) {
        node_[me].lo[k] = b.lo[k];
        node_[me].hi[k] = b.hi[k];
    }
    if (count <= size_t(kBvhLeaf)) {
        node_[me].first = uint32_t(first);
        node_[me].meta = uint32_t(count);
        ++leaves_;
        esc_[me] = node_.size();
        return me;
    }
    Bounds cb;
    for (size_t i = 0; i < count; ++i) cb.add_point(&cen_[idx[first + i] * 3]);
    int axis = 0;
    float ext = cb.hi[0] - cb.lo[0];
    for (int k = 1; k < 3; ++k)
        if (cb.hi[k] - cb.lo[k] > ext) { ext = cb.hi[k] - cb.lo[k]; axis = k; }
    size_t mid = first + count / 2;
    if (ext > 1e-6f) {
        const float k0 = float(kBins) / ext;
        Bounds bin[kBins];
        size_t cnt[kBins] = {};
        for (size_t i = 0; i < count; ++i) {
            const uint32_t j = idx[first + i];
            int bi = int((cen_[j * 3 + axis] - cb.lo[axis]) * k0);
            bi = (std::max)(0, (std::min)(kBins - 1, bi));
            bin[bi].add(&lo_[j * 3], &hi_[j * 3]);
            ++cnt[bi];
        }
        // The sweep: left to right accumulating, then right to left, so
        // each of the eleven cuts costs a constant.
        float la[kBins], ra[kBins];
        size_t ln[kBins], rn[kBins];
        Bounds acc;
        size_t an = 0;
        for (int i = 0; i < kBins; ++i) {
            acc.add(bin[i].lo, bin[i].hi);
            an += cnt[i];
            la[i] = acc.area();
            ln[i] = an;
        }
        Bounds acc2;
        size_t an2 = 0;
        for (int i = kBins - 1; i >= 0; --i) {
            acc2.add(bin[i].lo, bin[i].hi);
            an2 += cnt[i];
            ra[i] = acc2.area();
            rn[i] = an2;
        }
        int best = -1;
        float bestc = 1e30f;
        for (int i = 0; i < kBins - 1; ++i) {
            if (ln[i] == 0 || rn[i + 1] == 0) continue;
            const float c = la[i] * float(ln[i]) + ra[i + 1] * float(rn[i + 1]);
            if (c < bestc) { bestc = c; best = i; }
        }
        if (best >= 0) {
            const float cut = cb.lo[axis] + float(best + 1) / k0;
            std::vector<uint32_t>::iterator b0 = idx.begin() + ptrdiff_t(first);
            std::vector<uint32_t>::iterator b1 = b0 + ptrdiff_t(count);
            const std::vector<float>& cen = cen_;
            const int ax = axis;
            std::vector<uint32_t>::iterator m =
                std::partition(b0, b1, [&cen, ax, cut](uint32_t j) {
                    return cen[size_t(j) * 3 + size_t(ax)] < cut;
                });
            mid = size_t(m - idx.begin());
            if (mid == first || mid == first + count) mid = first + count / 2;
        }
    }
    if (mid == first || mid == first + count) {
        // Every centroid in one place: the median keeps the depth bounded.
        const std::vector<float>& cen = cen_;
        const int ax = axis;
        std::nth_element(idx.begin() + ptrdiff_t(first), idx.begin() + ptrdiff_t(first + count / 2),
                         idx.begin() + ptrdiff_t(first + count),
                         [&cen, ax](uint32_t a, uint32_t c) {
                             return cen[size_t(a) * 3 + size_t(ax)] <
                                    cen[size_t(c) * 3 + size_t(ax)];
                         });
        mid = first + count / 2;
    }
    node_[me].first = 0;
    node_[me].meta = 0;   // an inner node: its near child is me + 1
    build_range(idx, first, mid - first, depth + 1);
    build_range(idx, mid, first + count - mid, depth + 1);
    esc_[me] = node_.size();
    return me;
}

float BuildBvh::box_entry(size_t i, const float p[3], const float d[3], int& face) const {
    ++tests_;
    const Structures::Box& bx = box_[i];
    float ox, oy, oz;
    bg_box_point(p[0] - bx.c[0], p[1] - bx.c[1], p[2] - bx.c[2], bx.cs, bx.sn, bx.cp, bx.sn_p,
                 ox, oy, oz);
    float dx, dy, dz;
    bg_dir_in_box(d[0], d[1], d[2], bx.cs, bx.sn, bx.cp, bx.sn_p, dx, dy, dz);
    return bg_ray_t_face(ox, oy, oz, dx, dy, dz, bx.h[0], bx.h[1], bx.h[2], face);
}

// The node's own slab test, in the WORLD. The same push off zero bg_ray_t
// uses: a ray straight up has x and z exactly zero and the inf a reciprocal
// gives then multiplies a zero extent into a NaN.
static inline bool node_hit(const BvhNode& nd, const float p[3], const float inv[3], float tmax) {
    float tn = 0.0f, tf = tmax;
    for (int k = 0; k < 3; ++k) {
        const float a = (nd.lo[k] - p[k]) * inv[k];
        const float b = (nd.hi[k] - p[k]) * inv[k];
        tn = (std::max)(tn, (std::min)(a, b));
        tf = (std::min)(tf, (std::max)(a, b));
    }
    return tf >= tn;
}

static inline void ray_inv(const float d[3], float inv[3]) {
    for (int k = 0; k < 3; ++k) {
        const float e = d[k] >= 0.0f ? (std::max)(d[k], 1e-6f) : (std::min)(d[k], -1e-6f);
        inv[k] = 1.0f / e;
    }
}

int BuildBvh::nearest(const float p[3], const float d[3], float& tmax, int& face) const {
    face = -1;
    int hit = -1;
    if (node_.empty()) return -1;
    float inv[3];
    ray_inv(d, inv);
    uint32_t i = 0;
    while (i != kBvhEnd) {
        const BvhNode& nd = node_[i];
        const uint32_t cnt = nd.meta & 0xFFu;
        const uint32_t nxt = nd.meta >> 8;
        if (node_hit(nd, p, inv, (std::min)(tmax, kBgReach))) {
            if (cnt != 0u) {
                for (uint32_t q = 0; q < cnt; ++q) {
                    int f = -1;
                    const float t = box_entry(size_t(nd.first + q), p, d, f);
                    if (t < tmax) { tmax = t; face = f; hit = int(nd.first + q); }
                }
                i = nxt;
            } else {
                i = i + 1u;
            }
        } else {
            i = nxt;
        }
    }
    return hit;
}

bool BuildBvh::occluded(const float p[3], const float d[3], float tmax, int skip) const {
    if (node_.empty()) return false;
    float inv[3];
    ray_inv(d, inv);
    uint32_t i = 0;
    while (i != kBvhEnd) {
        const BvhNode& nd = node_[i];
        const uint32_t cnt = nd.meta & 0xFFu;
        const uint32_t nxt = nd.meta >> 8;
        if (node_hit(nd, p, inv, (std::min)(tmax, kBgReach))) {
            if (cnt != 0u) {
                for (uint32_t q = 0; q < cnt; ++q) {
                    if (int(nd.first + q) == skip) continue;
                    int f = -1;
                    if (box_entry(size_t(nd.first + q), p, d, f) < tmax) return true;
                }
                i = nxt;
            } else {
                i = i + 1u;
            }
        } else {
            i = nxt;
        }
    }
    return false;
}

void BuildBvh::at_point(const float p[3], std::vector<uint32_t>& out) const {
    if (node_.empty()) return;
    uint32_t i = 0;
    while (i != kBvhEnd) {
        const BvhNode& nd = node_[i];
        const uint32_t cnt = nd.meta & 0xFFu;
        const uint32_t nxt = nd.meta >> 8;
        bool in = true;
        for (int k = 0; k < 3 && in; ++k)
            if (p[k] < nd.lo[k] || p[k] > nd.hi[k]) in = false;
        if (in) {
            if (cnt != 0u) {
                for (uint32_t q = 0; q < cnt; ++q) {
                    const size_t j = size_t(nd.first + q);
                    bool ok = true;
                    for (int k = 0; k < 3 && ok; ++k)
                        if (p[k] < lo_[j * 3 + k] || p[k] > hi_[j * 3 + k]) ok = false;
                    if (ok) out.push_back(uint32_t(j));
                }
                i = nxt;
            } else {
                i = i + 1u;
            }
        } else {
            i = nxt;
        }
    }
}

void BuildBvh::in_sphere(const float p[3], float r, std::vector<uint32_t>& out) const {
    if (node_.empty()) return;
    const float r2 = r * r;
    auto near_aabb = [&](const float l[3], const float h[3]) {
        float d2 = 0.0f;
        for (int k = 0; k < 3; ++k) {
            const float v = p[k] < l[k] ? l[k] - p[k] : (p[k] > h[k] ? p[k] - h[k] : 0.0f);
            d2 += v * v;
        }
        return d2 <= r2;
    };
    uint32_t i = 0;
    while (i != kBvhEnd) {
        const BvhNode& nd = node_[i];
        const uint32_t cnt = nd.meta & 0xFFu;
        const uint32_t nxt = nd.meta >> 8;
        if (near_aabb(nd.lo, nd.hi)) {
            if (cnt != 0u) {
                for (uint32_t q = 0; q < cnt; ++q) {
                    const size_t j = size_t(nd.first + q);
                    if (near_aabb(&lo_[j * 3], &hi_[j * 3])) out.push_back(uint32_t(j));
                }
                i = nxt;
            } else {
                i = i + 1u;
            }
        } else {
            i = nxt;
        }
    }
}

int BuildBvh::nearest_brute(const float p[3], const float d[3], float& tmax, int& face) const {
    face = -1;
    int hit = -1;
    for (size_t i = 0; i < box_.size(); ++i) {
        int f = -1;
        const float t = box_entry(i, p, d, f);
        if (t < tmax) { tmax = t; face = f; hit = int(i); }
    }
    return hit;
}

}  // namespace build
}  // namespace engine
