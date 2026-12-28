#include "engine/svdag/brick_store.h"

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <vector>

namespace engine {
namespace {

inline int floor_div(int a, int b) {
    // Voxel coordinates go negative -- the world is centred on the origin
    // (invariant 6) -- and C's integer division truncates toward zero, which
    // would put voxel -1 and voxel 0 in the same brick.
    return a >= 0 ? a / b : -(((-a) + b - 1) / b);
}

inline int floor_mod(int a, int b) {
    const int m = a % b;
    return m < 0 ? m + b : m;
}

inline int voxel_of(float w) {
    return static_cast<int>(std::floor(w / kEditVoxel));
}

template <typename T>
bool read_pod(FILE* f, T& v) {
    return std::fread(&v, sizeof(T), 1, f) == 1;
}

}  // namespace

Brick& BrickStore::touch(const BrickKey& k, bool& created) {
    std::unordered_map<BrickKey, Brick, BrickKeyHash>::iterator it = bricks_.find(k);
    if (it != bricks_.end()) {
        created = false;
        return it->second;
    }
    created = true;
    Brick& b = bricks_[k];
    std::memset(b.edited, 0, sizeof(b.edited));
    std::memset(b.material, 0, sizeof(b.material));
    // density is left alone on purpose: a voxel whose edited bit is clear is
    // never read, and zeroing 4096 floats per brick would be work for nothing.
    dirty_.push_back(k);
    return b;
}

bool BrickStore::edit_sphere(float cx, float cy, float cz, float radius,
                             float strength, uint8_t material,
                             const std::function<void(const int*, size_t, float*)>& base,
                             float out_min[3], float out_max[3],
                             const std::function<float(float, float, float, float)>& air_above) {
    SpherePlan plan;
    if (!plan_sphere(cx, cy, cz, radius, strength, material, base, air_above, plan)) return false;
    apply(plan);
    for (int k = 0; k < 3; ++k) { out_min[k] = plan.lo[k]; out_max[k] = plan.hi[k]; }
    return true;
}

bool BrickStore::plan_sphere(float cx, float cy, float cz, float radius,
                             float strength, uint8_t material,
                             const std::function<void(const int*, size_t, float*)>& base,
                             const std::function<float(float, float, float, float)>& air_above,
                             SpherePlan& out) const {
    out = SpherePlan();
    out.material = material;
    if (radius <= 0.0f) return false;

    // The band past the rim: the rock points beside the new surface carry
    // their distance to it. Without it the mesher interpolated between an
    // air point and the field's rock value -- metres, under ground -- and
    // every vertex landed beside the air point: dug walls in half-metre
    // steps, a jagged waterline wherever one crossed the sea.
    const float reach = radius + kEditBand;
    const int v0x = voxel_of(cx - reach), v1x = voxel_of(cx + reach);
    const int v0y = voxel_of(cy - reach);
    int v1y = voxel_of(cy + reach);
    const int v0z = voxel_of(cz - reach), v1z = voxel_of(cz + reach);

    // The open sky over the footprint, one bound per brick column (8 m):
    // a dig need not write air that was already air (see the header).
    const int b0x = floor_div(v0x, kBrickSide), b1x = floor_div(v1x, kBrickSide);
    const int b0z = floor_div(v0z, kBrickSide), b1z = floor_div(v1z, kBrickSide);
    const int nbx = b1x - b0x + 1;
    std::vector<float> sky;
    if (air_above && strength < 0.0f) {
        sky.resize(size_t(nbx) * size_t(b1z - b0z + 1));
        const float side = float(kBrickSide) * kEditVoxel;
        float top = -1.0e30f;
        for (int bz = b0z; bz <= b1z; ++bz)
            for (int bx = b0x; bx <= b1x; ++bx) {
                const float a = air_above(float(bx) * side, float(bz) * side, float(bx + 1) * side,
                                          float(bz + 1) * side) + kEditBand;
                sky[size_t(bz - b0z) * nbx + size_t(bx - b0x)] = a;
                top = std::max(top, a);
            }
        // Nothing over the sky is written but what the player already owns,
        // so the walk (and the index below) stops at the higher of the two.
        // A crater's sphere reaches 60 m over the ground; this is what keeps
        // a 90 m one from visiting 27 million lattice points to write one.
        const float lo3[3] = {cx - reach, cy - reach, cz - reach}, hi3[3] = {cx + reach, cy + reach, cz + reach};
        std::vector<BrickKey> owned;
        bricks_in_box(lo3, hi3, owned);
        int ytop = voxel_of(top) + 1;
        for (const BrickKey& k : owned) ytop = std::max(ytop, (k.y + 1) * kBrickSide);
        v1y = std::min(v1y, ytop);
    }
    if (v1y < v0y) return false;

    // Gather first: the field is asked only where it can matter, all at
    // once (`base` may spread a big batch over threads). A point more than
    // kEditBand inside the sphere needs no answer: every lattice neighbour
    // is inside too (the distance is 1-Lipschitz), so no surface crosses an
    // edge it ends, and the sphere's distance alone stands there. Asked
    // everywhere, an 8 m dig took 24 thousand field calls, 30 ms.
    struct Pt { int x, y, z; float d, old; bool owned; };
    std::vector<Pt> pts;
    std::vector<int> need_xyz;
    std::vector<size_t> need_at;
    for (int vz = v0z; vz <= v1z; ++vz) {
        for (int vy = v0y; vy <= v1y; ++vy) {
            for (int vx = v0x; vx <= v1x; ++vx) {
                // Voxel v's value is what the mesher reads at the lattice
                // POINT v x kEditVoxel (surface_nets.hlsl floors the corner's
                // position), so that is where its distance is measured. It
                // was measured from the voxel's middle, which put every edit
                // a quarter voxel off towards +x +y +z -- nothing at 3.5 m,
                // the whole hole at 0.5.
                const float wx = float(vx) * kEditVoxel;
                const float wy = float(vy) * kEditVoxel;
                const float wz = float(vz) * kEditVoxel;
                const float dx = wx - cx, dy = wy - cy, dz = wz - cz;
                const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (d >= reach) continue;
                Pt p = {vx, vy, vz, d, 0.0f, false};
                p.owned = edited_at(vx, vy, vz, p.old);
                if (!p.owned && !sky.empty() &&
                    wy > sky[size_t(floor_div(vz, kBrickSide) - b0z) * nbx + size_t(floor_div(vx, kBrickSide) - b0x)])
                    continue;
                if (!p.owned && d - radius > -kEditBand) {
                    need_at.push_back(pts.size());
                    need_xyz.push_back(vx);
                    need_xyz.push_back(vy);
                    need_xyz.push_back(vz);
                }
                pts.push_back(p);
            }
        }
    }
    if (!need_at.empty()) {
        std::vector<float> got(need_at.size());
        base(need_xyz.data(), need_at.size(), got.data());
        for (size_t k = 0; k < need_at.size(); ++k) pts[need_at[k]].old = got[k];
    }

    // Every gathered point by its lattice position, for the roof test below.
    const int nx = v1x - v0x + 1, ny = v1y - v0y + 1, nz = v1z - v0z + 1;
    std::vector<int> at(size_t(nx) * ny * nz, -1);
    for (size_t k = 0; k < pts.size(); ++k)
        at[(size_t(pts[k].z - v0z) * ny + size_t(pts[k].y - v0y)) * nx + size_t(pts[k].x - v0x)] = int(k);
    auto find_pt = [&](int x, int y, int z) -> const Pt* {
        if (x < v0x || x > v1x || y < v0y || y > v1y || z < v0z || z > v1z) return nullptr;
        const int k = at[(size_t(z - v0z) * ny + size_t(y - v0y)) * nx + size_t(x - v0x)];
        return k < 0 ? nullptr : &pts[size_t(k)];
    };
    // A dig that stops just short of the surface leaves a roof thinner than
    // the lattice: rock carved on one side, air on the other, and no point
    // left rock between them -- a hole in the ground the dig never reached.
    // So before a rock point is carved, each neighbour that is air and
    // OUTSIDE the sphere is asked: along the edge between them, does the
    // sphere's boundary come before the surface's? Then rock remains there,
    // and the point stays rock: the roof is drawn a voxel thick where it is
    // thinner, never as a hole. A dig that does break through (the surface
    // first) carves as before.
    auto keeps_roof = [&](const Pt& p, float sd_p) {
        static const int kN[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        for (int n = 0; n < 6; ++n) {
            const Pt* a = find_pt(p.x + kN[n][0], p.y + kN[n][1], p.z + kN[n][2]);
            if (!a) continue;
            const float sd_a = a->d - radius;
            if (sd_a <= 0.0f || a->old >= 0.0f) continue;      // carved too, or rock
            const float t_ground = p.old / (p.old - a->old);    // where the surface crosses, P to A
            const float t_sphere = -sd_p / (sd_a - sd_p);       // where the sphere's boundary does
            if (t_sphere < t_ground) return true;
        }
        return false;
    };

    // The column map's top for every column carved, found here once a
    // column rather than four hash updates a voxel in apply().
    std::vector<int> col_top(size_t(nx) * nz, INT32_MIN);
    int w0[3] = {v1x, v1y, v1z}, w1[3] = {v0x, v0y, v0z};   // what will be written
    // Every point's new value is decided first (`nv`, written or not), so
    // the crumbling pass below can look at its neighbours' outcome; then
    // they are emitted in the gathered order (lattice order, x fastest).
    const float kRim = 1.0e-3f;
    std::vector<float> nv(pts.size(), 0.0f);
    std::vector<char> wr(pts.size(), 0);
    for (size_t pi = 0; pi < pts.size(); ++pi) {
        const Pt& p = pts[pi];
        const float d = p.d;
        // What is there now: an earlier edit's value, or the field (an
        // unowned point deep inside has none, and needs none).
        const bool known = p.owned || d - radius > -kEditBand;
        const float old = p.old;

        // The sphere's signed distance, positive outside: a dig is the rock
        // that was there AND outside the sphere, min(old, d - r); a fill the
        // reverse. Overlapping edits add up by the same rule, and nothing is
        // written where the sphere changes nothing -- air a dig passes
        // through, rock past its band. Never zero inside (neither air nor
        // rock): a point on the rim is kept a hair on the edit's side.
        const float sd = d - radius;
        float v;
        if (strength < 0.0f) {
            if (known && old <= sd) continue;
            v = sd;
            if (d < radius) v = std::min(v, -kRim);
            if (known && old > 0.0f && v < 0.0f && keeps_roof(p, sd)) continue;
        } else {
            if (known && old >= -sd) continue;
            v = -sd;
            if (d < radius) v = std::max(v, kRim);
        }
        nv[pi] = v;
        wr[pi] = 1;
    }

    // A SHEET OF GROUND A LATTICE POINT THICK CRUMBLES. A dig centred on a
    // lattice point leaves its equator's ring exactly ON the sphere (d - r =
    // 0), which the mesher counts as air. Where the original ground lies a
    // few centimetres over the next lattice layer, the point above such a
    // ring point stays barely rock with open sky over it: a shelf one point
    // thick over the hole, which surface nets drew as a FIN sticking out at a
    // pit's rim and corners (an offline replica of a 2.5 m pit over 4-25 cm
    // of micro-relief: 9-21 downward faces near the top, none with this).
    // So a point this dig OPENED (rock before, <= 0 now) at or below the
    // sphere's centre, with rock straight above it and air above that,
    // takes that rock with it. Above the centre is the dig's own cap, where
    // a thin roof is keeps_roof's business, not this; and a buried dig has
    // rock over the rock, so nothing there is a sheet.
    // BIOMES_DIG_NO_CRUMBLE=1 leaves the sheets standing (the A/B).
    static const bool no_crumble = std::getenv("BIOMES_DIG_NO_CRUMBLE") != nullptr;
    if (strength < 0.0f && !no_crumble) {
        auto final_of = [&](const Pt* q, float& out_v) -> bool {
            if (!q) return false;
            const size_t qi = size_t(q - pts.data());
            if (wr[qi]) { out_v = nv[qi]; return true; }
            if (!(q->owned || q->d - radius > -kEditBand)) return false;   // no value asked for it
            out_v = q->old;
            return true;
        };
        const int cyv = voxel_of(cy + 0.5f * kEditVoxel);   // the centre's lattice layer
        for (size_t pi = 0; pi < pts.size(); ++pi) {
            const Pt& p = pts[pi];
            if (!wr[pi] || nv[pi] > 0.0f || p.old <= 0.0f || p.y > cyv) continue;
            if (!(p.owned || p.d - radius > -kEditBand)) continue;   // a deep inside point: no "before"
            const Pt* up = find_pt(p.x, p.y + 1, p.z);
            const Pt* up2 = find_pt(p.x, p.y + 2, p.z);
            float vu = 0.0f, vu2 = 0.0f;
            if (!final_of(up, vu) || !final_of(up2, vu2)) continue;
            if (vu > 0.0f && vu2 <= 0.0f) {
                const size_t ui = size_t(up - pts.data());
                nv[ui] = -kRim;
                wr[ui] = 1;
            }
        }
    }

    for (size_t pi = 0; pi < pts.size(); ++pi) {
        if (!wr[pi]) continue;
        const int vx = pts[pi].x, vy = pts[pi].y, vz = pts[pi].z;
        const float v = nv[pi];
        out.xyz.push_back(vx);
        out.xyz.push_back(vy);
        out.xyz.push_back(vz);
        out.v.push_back(v);
        // The column map is for ground that MOVED (grass, settling trees):
        // the band's rock stays rock, and marking it bared grass a metre
        // round every hole and over tunnels a metre deeper than before.
        if (v < 0.0f) {
            int& t = col_top[size_t(vz - v0z) * nx + size_t(vx - v0x)];
            t = std::max(t, vy);
        }
        w0[0] = std::min(w0[0], vx); w0[1] = std::min(w0[1], vy); w0[2] = std::min(w0[2], vz);
        w1[0] = std::max(w1[0], vx); w1[1] = std::max(w1[1], vy); w1[2] = std::max(w1[2], vz);
    }
    if (out.v.empty()) return false;
    for (int vz = v0z; vz <= v1z; ++vz)
        for (int vx = v0x; vx <= v1x; ++vx) {
            const int t = col_top[size_t(vz - v0z) * nx + size_t(vx - v0x)];
            if (t == INT32_MIN) continue;
            out.columns.push_back(vx);
            out.columns.push_back(t);
            out.columns.push_back(vz);
        }

    // One voxel past what is WRITTEN: an edited point on a chunk's border is
    // also its neighbour's ghost corner, and that neighbour must re-mesh too.
    // It was the whole sphere, which for a crater is mostly sky nobody wrote:
    // every chunk, nav tile and light face over it was told the ground moved.
    for (int k = 0; k < 3; ++k) {
        out.lo[k] = float(w0[k]) * kEditVoxel - kEditVoxel;
        out.hi[k] = float(w1[k]) * kEditVoxel + kEditVoxel;
    }
    return true;
}

void BrickStore::apply(const SpherePlan& plan) {
    if (plan.v.empty()) return;
    // Points come in lattice order, x fastest, so a run of sixteen shares a
    // brick: look it up once per run, not once per point.
    Brick* b = nullptr;
    BrickKey cur = {INT32_MIN, INT32_MIN, INT32_MIN};
    for (size_t i = 0; i < plan.v.size(); ++i) {
        const int vx = plan.xyz[3 * i], vy = plan.xyz[3 * i + 1], vz = plan.xyz[3 * i + 2];
        BrickKey key;
        key.x = floor_div(vx, kBrickSide);
        key.y = floor_div(vy, kBrickSide);
        key.z = floor_div(vz, kBrickSide);
        if (!b || !(key == cur)) {
            bool created = false;
            b = &touch(key, created);   // node-based map: the reference survives later inserts
            // Re-edited: the pool's copy is stale either way, and the list
            // is deduplicated when it is drained.
            if (!created) dirty_.push_back(key);
            cur = key;
        }
        const int li = (floor_mod(vz, kBrickSide) * kBrickSide + floor_mod(vy, kBrickSide)) * kBrickSide +
                       floor_mod(vx, kBrickSide);
        b->density[li] = plan.v[i];
        b->material[li] = plan.material;
        b->edited[li >> 5] |= (1u << (li & 31));
    }
    for (size_t i = 0; i + 2 < plan.columns.size(); i += 3)
        mark_column(plan.columns[i], plan.columns[i + 1], plan.columns[i + 2]);
    ++generation_;
}

void BrickStore::put(const BrickKey& k, const Brick* b) {
    const bool had = bricks_.count(k) != 0;
    if (!b) bricks_.erase(k);
    else {
        bool created = false;
        touch(k, created) = *b;
    }
    if (had) dirty_.push_back(k);
    // Its columns, whose tops may have come down: from every brick that reaches them.
    // One that was not here can only have raised them.
    if (had)
        for (int z = -1; z < kBrickSide; ++z)
            for (int x = -1; x < kBrickSide; ++x)
                column_top_.erase((uint64_t(uint32_t(k.x * kBrickSide + x)) << 32) | uint64_t(uint32_t(k.z * kBrickSide + z)));
    for (const auto& kv : bricks_) {
        const BrickKey& o = kv.first;
        if (had ? std::abs(o.x - k.x) > 1 || std::abs(o.z - k.z) > 1 : !(o == k)) continue;
        for (int i = 0; i < kBrickVoxels; ++i) {
            if ((kv.second.edited[i >> 5] & (1u << (i & 31))) == 0 || kv.second.density[i] >= 0.0f) continue;
            mark_column(o.x * kBrickSide + i % kBrickSide, o.y * kBrickSide + (i / kBrickSide) % kBrickSide,
                        o.z * kBrickSide + i / (kBrickSide * kBrickSide));
        }
    }
    ++generation_;
}

bool BrickStore::edited_at(int vx, int vy, int vz, float& out_d) const {
    if (bricks_.empty()) return false;
    BrickKey key;
    key.x = floor_div(vx, kBrickSide);
    key.y = floor_div(vy, kBrickSide);
    key.z = floor_div(vz, kBrickSide);
    std::unordered_map<BrickKey, Brick, BrickKeyHash>::const_iterator it = bricks_.find(key);
    if (it == bricks_.end()) return false;
    const int li = (floor_mod(vz, kBrickSide) * kBrickSide + floor_mod(vy, kBrickSide)) * kBrickSide +
                   floor_mod(vx, kBrickSide);
    if ((it->second.edited[li >> 5] & (1u << (li & 31))) == 0) return false;
    out_d = it->second.density[li];
    return true;
}

void BrickStore::bricks_in_box(const float lo[3], const float hi[3],
                               std::vector<BrickKey>& out) const {
    out.clear();
    if (bricks_.empty()) return;

    const int b0x = floor_div(voxel_of(lo[0]), kBrickSide);
    const int b1x = floor_div(voxel_of(hi[0]), kBrickSide);
    const int b0y = floor_div(voxel_of(lo[1]), kBrickSide);
    const int b1y = floor_div(voxel_of(hi[1]), kBrickSide);
    const int b0z = floor_div(voxel_of(lo[2]), kBrickSide);
    const int b1z = floor_div(voxel_of(hi[2]), kBrickSide);

    // Walk whichever is smaller: the box's brick cells, or the bricks. A
    // coarse chunk is a BIG box -- LOD 6 spans 1056 m, 132 bricks a side, and
    // LOD 7 264 -- so walking its cells was 2.3 and 18 MILLION hash lookups to
    // find a handful of bricks, 30-100 ms of a frame for every coarse chunk
    // meshed once the world held a single edit. Standing on a LOD 6 ring
    // boundary re-meshed them every time the camera bobbed across it.
    // Either way the result is in the cell walk's z, y, x order.
    const double cells = double(b1x - b0x + 1) * double(b1y - b0y + 1) * double(b1z - b0z + 1);
    if (cells > double(bricks_.size())) {
        for (const auto& kv : bricks_) {
            const BrickKey& k = kv.first;
            if (k.x < b0x || k.x > b1x || k.y < b0y || k.y > b1y || k.z < b0z || k.z > b1z) continue;
            out.push_back(k);
        }
        std::sort(out.begin(), out.end(), [](const BrickKey& a, const BrickKey& b) {
            if (a.z != b.z) return a.z < b.z;
            if (a.y != b.y) return a.y < b.y;
            return a.x < b.x;
        });
        return;
    }

    for (int bz = b0z; bz <= b1z; ++bz) {
        for (int by = b0y; by <= b1y; ++by) {
            for (int bx = b0x; bx <= b1x; ++bx) {
                BrickKey k;
                k.x = bx; k.y = by; k.z = bz;
                if (bricks_.find(k) == bricks_.end()) continue;
                out.push_back(k);
            }
        }
    }
}

void BrickStore::take_dirty(std::vector<BrickKey>& out) {
    out.clear();
    out.swap(dirty_);
    // The same brick is pushed once per edited voxel, so the list is mostly
    // duplicates. Sorting 500 entries to collapse them is cheaper than
    // uploading one brick 500 times.
    std::sort(out.begin(), out.end(), [](const BrickKey& a, const BrickKey& b) {
        if (a.x != b.x) return a.x < b.x;
        if (a.y != b.y) return a.y < b.y;
        return a.z < b.z;
    });
    out.erase(std::unique(out.begin(), out.end()), out.end());
}

const Brick* BrickStore::find(const BrickKey& k) const {
    std::unordered_map<BrickKey, Brick, BrickKeyHash>::const_iterator it = bricks_.find(k);
    return it == bricks_.end() ? nullptr : &it->second;
}

size_t BrickStore::edited_voxels() const {
    size_t n = 0;
    for (std::unordered_map<BrickKey, Brick, BrickKeyHash>::const_iterator it = bricks_.begin();
         it != bricks_.end(); ++it) {
        for (int w = 0; w < kBrickMaskWords; ++w) {
            uint32_t m = it->second.edited[w];
            while (m) { m &= m - 1; ++n; }
        }
    }
    return n;
}

bool BrickStore::save(const std::string& path, uint32_t field_id,
                      std::string& error) const {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { error = "could not open " + path + " for writing"; return false; }

    const uint32_t magic = kSaveMagic, fmt = kSaveFormat;
    const uint32_t count = static_cast<uint32_t>(bricks_.size());
    std::fwrite(&magic, 4, 1, f);
    std::fwrite(&fmt, 4, 1, f);
    std::fwrite(&field_id, 4, 1, f);
    std::fwrite(&count, 4, 1, f);

    for (std::unordered_map<BrickKey, Brick, BrickKeyHash>::const_iterator it = bricks_.begin();
         it != bricks_.end(); ++it) {
        const int32_t kx = it->first.x, ky = it->first.y, kz = it->first.z;
        std::fwrite(&kx, 4, 1, f);
        std::fwrite(&ky, 4, 1, f);
        std::fwrite(&kz, 4, 1, f);
        std::fwrite(it->second.edited, 4, kBrickMaskWords, f);

        // Only the voxels this brick owns. A dug hole touches a few hundred
        // voxels in bricks of four thousand, so writing all of them would make
        // the file around twenty times larger than the edits in it.
        for (int i = 0; i < kBrickVoxels; ++i) {
            if ((it->second.edited[i >> 5] & (1u << (i & 31))) == 0) continue;
            std::fwrite(&it->second.density[i], 4, 1, f);
            std::fwrite(&it->second.material[i], 1, 1, f);
        }
    }
    std::fclose(f);
    return true;
}

bool BrickStore::load(const std::string& path, uint32_t expect_field_id,
                      std::string& error, bool& field_mismatch) {
    field_mismatch = false;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { error = "could not open " + path; return false; }

    uint32_t magic = 0, fmt = 0, field_id = 0, count = 0;
    if (!read_pod(f, magic) || !read_pod(f, fmt) || !read_pod(f, field_id) ||
        !read_pod(f, count)) {
        std::fclose(f);
        error = "truncated header in " + path;
        return false;
    }
    if (magic != kSaveMagic) { std::fclose(f); error = path + " is not an edit file"; return false; }
    if (fmt != kSaveFormat) {
        std::fclose(f);
        error = "edit file format " + std::to_string(fmt) + ", expected " +
                std::to_string(kSaveFormat);
        return false;
    }
    // Loaded anyway, but the caller is told. The edits are absolute, so they
    // are still exactly what the player made -- it is the terrain AROUND them
    // that a different field would have moved.
    if (field_id != expect_field_id) field_mismatch = true;

    bricks_.clear();
    dirty_.clear();
    column_top_.clear();
    column_tiles_.clear();
    ++generation_;
    for (uint32_t b = 0; b < count; ++b) {
        int32_t kx = 0, ky = 0, kz = 0;
        if (!read_pod(f, kx) || !read_pod(f, ky) || !read_pod(f, kz)) {
            std::fclose(f);
            error = "truncated brick in " + path;
            return false;
        }
        BrickKey key;
        key.x = kx; key.y = ky; key.z = kz;
        bool created = false;
        Brick& brick = touch(key, created);
        if (std::fread(brick.edited, 4, kBrickMaskWords, f) != kBrickMaskWords) {
            std::fclose(f);
            error = "truncated mask in " + path;
            return false;
        }
        for (int i = 0; i < kBrickVoxels; ++i) {
            if ((brick.edited[i >> 5] & (1u << (i & 31))) == 0) continue;
            if (!read_pod(f, brick.density[i]) || !read_pod(f, brick.material[i])) {
                std::fclose(f);
                error = "truncated voxels in " + path;
                return false;
            }
        }
    }
    std::fclose(f);
    // The column map is derived, never saved: rebuilt from what was read.
    column_top_.clear();
    column_tiles_.clear();
    for (std::unordered_map<BrickKey, Brick, BrickKeyHash>::const_iterator it = bricks_.begin();
         it != bricks_.end(); ++it) {
        for (int i = 0; i < kBrickVoxels; ++i) {
            if ((it->second.edited[i >> 5] & (1u << (i & 31))) == 0) continue;
            if (it->second.density[i] >= 0.0f) continue;   // as edit_sphere marks
            const int lx = i % kBrickSide, ly = (i / kBrickSide) % kBrickSide, lz = i / (kBrickSide * kBrickSide);
            mark_column(it->first.x * kBrickSide + lx, it->first.y * kBrickSide + ly, it->first.z * kBrickSide + lz);
        }
    }
    ++generation_;
    return true;
}

namespace {
inline uint64_t column_key(int sx, int sz) {
    return (uint64_t(uint32_t(sx)) << 32) | uint64_t(uint32_t(sz));
}
}  // namespace

void BrickStore::mark_column(int vx, int vy, int vz) {
    // Lattice point v reaches the surface over [v - 1, v + 1] voxels each
    // way (trilinear), which is half-voxel columns v - 1 and v.
    const float y = float(vy) * kEditVoxel;
    for (int dz = -1; dz <= 0; ++dz) {
        for (int dx = -1; dx <= 0; ++dx) {
            std::unordered_map<uint64_t, float>::iterator it = column_top_.find(column_key(vx + dx, vz + dz));
            if (it == column_top_.end()) {
                column_top_[column_key(vx + dx, vz + dz)] = y;
                column_tiles_.insert(tile_key(int(std::floor(float(vx + dx) * kEditVoxel / 64.0f)),
                                              int(std::floor(float(vz + dz) * kEditVoxel / 64.0f))));
            }
            else if (y > it->second) it->second = y;
        }
    }
}

bool BrickStore::column_top(int sx, int sz, float& out_top) const {
    if (column_top_.empty()) return false;
    std::unordered_map<uint64_t, float>::const_iterator it = column_top_.find(column_key(sx, sz));
    if (it == column_top_.end()) return false;
    out_top = it->second;
    return true;
}

}  // namespace engine
