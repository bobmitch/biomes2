#include "engine/server/ground_tile.h"

#include "worldgen/world.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <unordered_map>

namespace engine {
namespace server {

namespace {

int floor_div(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

struct Column {
    worldgen::DensityColumn c;
    int  v0 = 0, v1 = 0;     // lattice rows to sample; below is rock, above is air
    bool plain = false;      // density is h - y at every height
};

}  // namespace

void build_ground(const worldgen::SeedWorld& w, const worldgen::WorldParams& wp,
                  const worldgen::ArchetypeTable& t, const GroundInput& in, GroundTile& out) {
    const auto t0 = std::chrono::steady_clock::now();
    out = GroundTile();
    const int N = kGroundGrid;
    const float vx = kEditVoxel;
    const int gx = int(std::lround(float(in.tx) * kGroundTile / vx)), gz = int(std::lround(float(in.tz) * kGroundTile / vx));
    const float x0 = float(gx) * vx, z0 = float(gz) * vx;
    const float cave = worldgen::cave_bottom_in_box(w, x0, z0, x0 + float(N) * vx, z0 + float(N) * vx, 2.0f);
    const bool caves = cave < 1e30f;

    std::unordered_map<BrickKey, const Brick*, BrickKeyHash> edits;
    for (const auto& b : in.bricks) edits[b.first] = b.second.get();

    // --- each column, and the rows it has to be asked at ------------------
    std::vector<Column> cols(size_t(N) * N);
    int lo = 1 << 30, hi = -(1 << 30);
    for (int z = 0; z < N; ++z)
        for (int x = 0; x < N; ++x) {
            Column& c = cols[size_t(z) * N + x];
            c.c = worldgen::density_column(w, wp, t, float(gx + x) * vx, float(gz + z) * vx, vx);
            const float h = c.c.h;
            // Layer 6 moves the surface by at most this; the face and the beds only cut.
            const float ov = c.c.p.overhang_strength * wp.overhang_scale;
            const bool wall = w.wall_crest_m > 0.0f;
            float a = h - ov - 2.0f * c.c.p.strata_m - 1.0f, b = h + ov + 1.0f;
            if (wall) a -= 40.0f;
            if (c.c.arch) b += 60.0f;
            if (caves) a = (std::min)(a, cave);
            c.plain = ov <= 0.0f && c.c.p.strata_m <= 0.0f && c.c.p.cave_density <= 0.0f && !wall && !c.c.arch && !caves;
            c.v0 = int(std::floor(a / vx));
            c.v1 = int(std::ceil(b / vx));
            for (const auto& e : in.bricks) {
                if (floor_div(gx + x, kBrickSide) != e.first.x || floor_div(gz + z, kBrickSide) != e.first.z) continue;
                c.plain = false;
                c.v0 = (std::min)(c.v0, e.first.y * kBrickSide - 1);
                c.v1 = (std::max)(c.v1, (e.first.y + 1) * kBrickSide + 1);
            }
            lo = (std::min)(lo, c.v0);
            hi = (std::max)(hi, c.v1);
        }
    const int H = hi - lo + 1;

    // --- the density, and what kind of tile it is ---------------------------
    std::vector<float> d(size_t(H) * N * N);
    auto at = [&](int x, int y, int z) -> float& { return d[(size_t(z) * N + x) * H + y]; };
    out.heights.assign(size_t(N) * N, 1e30f);
    out.lo = 1e30f;
    out.hi = -1e30f;
    bool mesh = false;
    for (int z = 0; z < N; ++z)
        for (int x = 0; x < N; ++x) {
            const Column& c = cols[size_t(z) * N + x];
            float* dc = &at(x, 0, z);
            for (int y = 0; y < H; ++y) dc[y] = c.c.h - float(lo + y) * vx;
            float top = c.c.h;
            if (c.plain && in.by_column) {
                ++out.plain;
            } else {
                const Brick* br = nullptr;
                int bry = 1 << 30;
                const int bx = floor_div(gx + x, kBrickSide), bz = floor_div(gz + z, kBrickSide);
                const int lx = gx + x - bx * kBrickSide, lz = gz + z - bz * kBrickSide;
                for (int v = c.v0; v <= c.v1; ++v) {
                    float val = 0.0f;
                    bool mine = false;
                    if (!edits.empty()) {
                        const int by = floor_div(v, kBrickSide);
                        if (by != bry) {
                            BrickKey k;
                            k.x = bx; k.y = by; k.z = bz;
                            const auto it = edits.find(k);
                            br = it == edits.end() ? nullptr : it->second;
                            bry = by;
                        }
                        if (br) {
                            const int li = (lz * kBrickSide + (v - by * kBrickSide)) * kBrickSide + lx;
                            mine = (br->edited[li >> 5] & (1u << (li & 31))) != 0;
                            if (mine) val = br->density[li];
                        }
                    }
                    if (!mine) {
                        ++out.samples;
                        val = in.by_column ? worldgen::density_at(w, wp, t, c.c, float(v) * vx)
                                           : worldgen::terrain_density(w, wp, t, c.c.x, float(v) * vx, c.c.z, vx);
                    }
                    dc[v - lo] = val;
                }
                // The kernel's own test (surface_nets.hlsl cs_heights).
                int floors = 0, ceilings = 0;
                for (int y = H - 1; y >= 1; --y) {
                    const float above = dc[y], below = dc[y - 1];
                    if (above > 0.0f && below <= 0.0f) ++ceilings;
                    if (above <= 0.0f && below > 0.0f && ++floors == 1)
                        top = (float(lo + y - 1) + below / (below - above)) * vx;
                }
                if (ceilings > 0 || floors > 1) mesh = true;
            }
            out.heights[size_t(z) * N + x] = top;
            out.lo = (std::min)(out.lo, top);
            out.hi = (std::max)(out.hi, top);
        }

    // --- surface nets, for what a height grid cannot hold --------------------
    if (mesh) {
        out.mesh = true;
        out.heights.clear();
        const int C = N - 1;
        std::vector<int> cell(size_t(C) * C * (H - 1), -1);
        auto ci = [&](int x, int y, int z) -> int& { return cell[(size_t(z) * C + x) * (H - 1) + y]; };
        for (int z = 0; z < C; ++z)
            for (int x = 0; x < C; ++x)
                for (int y = 0; y < H - 1; ++y) {
                    float v[8];
                    int solid = 0;
                    for (int k = 0; k < 8; ++k) {
                        v[k] = at(x + (k & 1), y + ((k >> 1) & 1), z + (k >> 2));
                        solid += v[k] > 0.0f;
                    }
                    if (solid == 0 || solid == 8) continue;
                    float p[3] = {0, 0, 0};
                    int n = 0;
                    for (int axis = 0; axis < 3; ++axis)
                        for (int k = 0; k < 8; ++k) {
                            if (k & (1 << axis)) continue;
                            const int m = k | (1 << axis);
                            if ((v[k] > 0.0f) == (v[m] > 0.0f)) continue;
                            const float u = v[k] / (v[k] - v[m]);
                            p[0] += float(k & 1) + (axis == 0 ? u : 0.0f);
                            p[1] += float((k >> 1) & 1) + (axis == 1 ? u : 0.0f);
                            p[2] += float(k >> 2) + (axis == 2 ? u : 0.0f);
                            ++n;
                        }
                    ci(x, y, z) = int(out.verts.size() / 3);
                    out.verts.push_back((float(gx + x) + p[0] / float(n)) * vx);
                    out.verts.push_back((float(lo + y) + p[1] / float(n)) * vx);
                    out.verts.push_back((float(gz + z) + p[2] / float(n)) * vx);
                }
        // A quad across every lattice edge that crosses the surface, wound to
        // face the air.
        auto quad = [&](int a, int b, int c, int e, bool flip) {
            if (a < 0 || b < 0 || c < 0 || e < 0) return;
            const int q[6] = {a, b, c, a, c, e};
            for (int k = 0; k < 6; k += 3) {
                out.tris.push_back(unsigned(q[k]));
                out.tris.push_back(unsigned(q[k + (flip ? 2 : 1)]));
                out.tris.push_back(unsigned(q[k + (flip ? 1 : 2)]));
            }
        };
        for (int z = 0; z < C; ++z)
            for (int x = 0; x < C; ++x)
                for (int y = 1; y < H - 1; ++y) {
                    const bool s = at(x, y, z) > 0.0f;
                    if (x >= 1 && z >= 1 && s != (at(x, y + 1, z) > 0.0f))
                        quad(ci(x - 1, y, z - 1), ci(x - 1, y, z), ci(x, y, z), ci(x, y, z - 1), !s);
                    if (x < C - 1 && z >= 1 && s != (at(x + 1, y, z) > 0.0f))
                        quad(ci(x, y - 1, z - 1), ci(x, y, z - 1), ci(x, y, z), ci(x, y - 1, z), !s);
                    if (z < C - 1 && x >= 1 && s != (at(x, y, z + 1) > 0.0f))
                        quad(ci(x - 1, y - 1, z), ci(x, y - 1, z), ci(x, y, z), ci(x - 1, y, z), !s);
                }
    }
    out.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

}  // namespace server
}  // namespace engine
