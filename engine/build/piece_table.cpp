#include "engine/build/piece_table.h"
#include "worldgen/assign/json_lite.h"

#include <algorithm>
#include <cstring>
#include <cmath>
#include <cstdlib>
#include <stdexcept>

namespace engine {
namespace build {

namespace {

void parse_colour(const std::string& s, float out[3]) {
    if (s.size() != 7 || s[0] != '#') throw std::runtime_error("colour " + s + " is not #rrggbb");
    for (int k = 0; k < 3; ++k) {
        const std::string h = s.substr(size_t(1 + 2 * k), 2);
        out[k] = float(std::strtol(h.c_str(), nullptr, 16)) / 255.0f;
    }
}

float srgb_to_linear(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

// A box from lo to hi, into `v`/`idx`: six quads, flat normals, wound
// counter-clockwise seen from outside (what D3D front faces want here, as
// the other prop meshes are).
void add_box(std::vector<PieceDef::Vertex>& v, std::vector<uint32_t>& idx,
             const float lo[3], const float hi[3], float mat = 0.0f) {
    static const int kFaces[6][3] = {{0, 1, 2}, {0, 1, 2}, {1, 2, 0}, {1, 2, 0}, {2, 0, 1}, {2, 0, 1}};
    for (int f = 0; f < 6; ++f) {
        const int ax = kFaces[f][0], a1 = kFaces[f][1], a2 = kFaces[f][2];
        const bool top = (f & 1) != 0;
        float n[3] = {0, 0, 0};
        n[ax] = top ? 1.0f : -1.0f;
        const uint32_t base = uint32_t(v.size());
        for (int c = 0; c < 4; ++c) {
            PieceDef::Vertex x = {};
            x.pos[ax] = top ? hi[ax] : lo[ax];
            x.pos[a1] = (c == 0 || c == 3) ? lo[a1] : hi[a1];
            x.pos[a2] = (c < 2) ? lo[a2] : hi[a2];
            for (int k = 0; k < 3; ++k) x.nrm[k] = n[k];
            x.mat = mat;
            x.uv[0] = x.pos[a1];   // planar on the face
            x.uv[1] = x.pos[a2];
            v.push_back(x);
        }
        // Two triangles, turned the right way round for the facing.
        // CLOCKWISE SEEN FROM OUTSIDE, which is what D3D calls a front
        // face here (FrontCounterClockwise is FALSE and the rocks' meshes
        // are wound the same way). Wound the other way the boxes are
        // inside out: a thin wall still passes, because its two sides look
        // alike and the pixel shader turns the normal to the eye -- but a
        // chunky one like the workbench draws its own dark interior, which
        // is exactly how this was found.
        if (top) {
            idx.push_back(base); idx.push_back(base + 2); idx.push_back(base + 1);
            idx.push_back(base); idx.push_back(base + 3); idx.push_back(base + 2);
        } else {
            idx.push_back(base); idx.push_back(base + 1); idx.push_back(base + 2);
            idx.push_back(base); idx.push_back(base + 2); idx.push_back(base + 3);
        }
    }
}

// --- THE SNAP SKELETON -------------------------------------------------
// The points of ONE AXIS: every metre from end to end when the extent is
// a metre or more, both ends included; the axis's own MIDDLE when it is
// less, which is what "no build thickness" means written as arithmetic.
//
// The middle and not the origin, because "centrally in their models" is
// what a thin piece wants: a beam's line runs down the middle of the
// beam, not along its underside, so a beam resting on a post's head is
// half sunk into it rather than wholly above it -- and a floor meets a
// wall's head on its mid-thickness, which halves the 12 cm every such
// join buries. It makes no difference at all to a wall (whose thickness
// is centred on its origin already) or to a post.
//
// The count is n = ROUND(extent) spans, not floor and not ceil, so a 1 m
// edge is one span and grows no midpoint -- the midpoint that used to
// give a 1 m panel a third slot straddling both halves of a 2 m wall,
// the easiest of the three to point at and the one that tiles with
// nothing. A piece whose extent is not a whole number of metres (a
// workbench's 1.6 m) is divided as evenly as its nearest whole number
// allows rather than left with a stub.
void axis_points(float lo, float hi, std::vector<float>& out) {
    out.clear();
    const float e = hi - lo;
    if (e < 1.0f - 1e-4f) { out.push_back(0.5f * (lo + hi)); return; }
    int n = int(std::floor(e + 0.5f));
    if (n < 1) n = 1;
    for (int k = 0; k <= n; ++k) out.push_back(lo + e * float(k) / float(n));
}

void build_snaps(PieceDef& d) {
    std::vector<float> xs, ys, zs;
    // A RAFT joins nothing (it is placed on water, ADR-023): one point, at
    // its middle, because the loader insists every piece has one.
    if (d.kind == PieceKind::Raft) {
        d.snaps.push_back(SnapPoint());
        return;
    }
    // A ROOF CAP, A HIP AND A VALLEY are roofs, and theirs is a roof's
    // lattice: whole metres in PLAN, lifted onto the top surface -- r min,
    // r max, or the cap's two slopes -- so a corner's edges land on the
    // runs either side of it and a cap's eaves land on their ridges.
    if (d.kind == PieceKind::RoofCap || d.kind == PieceKind::RoofHip ||
        d.kind == PieceKind::RoofValley) {
        const float x0 = -0.5f * d.w, z0 = -0.5f * d.h;
        axis_points(-0.5f * d.w, 0.5f * d.w, xs);
        axis_points(-0.5f * d.h, 0.5f * d.h, zs);
        for (size_t i = 0; i < xs.size(); ++i)
            for (size_t k = 0; k < zs.size(); ++k) {
                SnapPoint s;
                s.p[0] = xs[i];
                s.p[2] = zs[k];
                if (d.kind == PieceKind::RoofCap) {
                    const float r = d.rise > 0.0f ? d.rise : 0.5f * d.h;
                    s.p[1] = r * (1.0f - std::fabs(zs[k]) / (0.5f * d.h));
                } else {
                    const float r = d.rise > 0.0f ? d.rise : d.w;
                    const float u = (xs[i] - x0) / d.w, v = (zs[k] - z0) / d.h;
                    s.p[1] = r * (d.kind == PieceKind::RoofHip ? (std::min)(u, v) : (std::max)(u, v));
                }
                d.snaps.push_back(s);
            }
        return;
    }
    // A GABLE's is a wall's lattice with the corner it does not have cut
    // away, and its top edge's own points added -- whole metres along x,
    // lifted onto the slope -- so a gable's top meets the points of the
    // roof that rests on it, one plate turned a quarter round.
    if (d.kind == PieceKind::Gable) {
        const float x0 = -0.5f * d.w;
        axis_points(d.lo[0], d.hi[0], xs);
        // Up it, the FOOT and every whole metre over it -- not the wall's
        // rule, which collapses a height under a metre to its middle: half a
        // metre of gable (a shallow cap's end) still stands on a wall top.
        for (float y = 0.0f; y <= d.h + 1e-3f; y += 1.0f) ys.push_back(y);
        for (size_t i = 0; i < xs.size(); ++i) {
            const float top = d.h * (xs[i] - x0) / d.w;
            bool on_top = false;
            for (size_t j = 0; j < ys.size(); ++j) {
                if (ys[j] > top + 1e-3f) continue;
                if (std::fabs(ys[j] - top) <= 1e-3f) on_top = true;
                SnapPoint s;
                s.p[0] = xs[i]; s.p[1] = ys[j]; s.p[2] = 0.0f;
                d.snaps.push_back(s);
            }
            if (!on_top) {
                SnapPoint s;
                s.p[0] = xs[i]; s.p[1] = top; s.p[2] = 0.0f;
                d.snaps.push_back(s);
            }
        }
        return;
    }
    if (d.kind == PieceKind::Roof45 || d.kind == PieceKind::Stair) {
        // A ROOF'S LATTICE IS LAID OUT IN PLAN AND LIFTED ONTO THE PLATE,
        // and a STAIR'S is the same thing for the same reason: its plan
        // run is a whole number of metres and its slope never is. That is
        // what lands a stair's foot on the floor it stands on and its head
        // on the floor it arrives at, with nothing having to say so.
        // The slope's own length is 2.83 m on a 2 x 2 at 45 degrees, and
        // for any pitch worth having it is not a whole number of metres;
        // its PLAN depth is. So the points are whole metres across and
        // whole metres deep, at whatever height the pitch puts them --
        // which is exactly what makes a roof's eave corner land on the
        // wall top it rests on, and on the ridge corner of the plate
        // below it, without a socket kind having to say either.
        const float rise = d.rise > 0.0f ? d.rise : d.h;
        axis_points(-0.5f * d.w, 0.5f * d.w, xs);
        axis_points(-0.5f * d.h, 0.5f * d.h, zs);
        for (size_t i = 0; i < xs.size(); ++i)
            for (size_t k = 0; k < zs.size(); ++k) {
                SnapPoint s;
                s.p[0] = xs[i];
                s.p[1] = rise * (zs[k] + 0.5f * d.h) / d.h;
                s.p[2] = zs[k];
                d.snaps.push_back(s);
            }
        return;
    }
    // Every other kind is a box, and ONE RULE SERVES ALL FOUR: the
    // lattice of its three axes, each collapsing to the origin wherever
    // the piece is under a metre through. A wall's thickness collapses, a
    // floor's does, a post's two cross sections do and a beam's both do
    // -- so a wall is a plane, a floor is a plane, and a post and a beam
    // are lines, with none of them named here.
    axis_points(d.lo[0], d.hi[0], xs);
    axis_points(d.lo[1], d.hi[1], ys);
    axis_points(d.lo[2], d.hi[2], zs);
    for (size_t i = 0; i < xs.size(); ++i)
        for (size_t j = 0; j < ys.size(); ++j)
            for (size_t k = 0; k < zs.size(); ++k) {
                SnapPoint s;
                s.p[0] = xs[i]; s.p[1] = ys[j]; s.p[2] = zs[k];
                d.snaps.push_back(s);
            }
}

// --- A CAMPFIRE, DRAWN ---------------------------------------------------
// A ring of stones, a teepee of logs leaning in over a bed of embers, all
// inside the box [lo, hi] -- w across, h up, thickness deep, the stones on
// the rim of the smaller of w and thickness. Procedural and fixed: every
// campfire is the same fire, as every wall is the same boards, and the
// randomness is an LCG of its own so nothing else's draws move.
struct FireRng {
    uint32_t s = 0x2545F491u;
    float next() { s = s * 1664525u + 1013904223u; return float(s >> 8) / 16777216.0f; }
    float in(float a, float b) { return a + (b - a) * next(); }
};

// A lumpy ellipsoid: a UV sphere of `sl` slices and `st` stacks, scaled by
// `r` (x along the ring's tangent, y up, z across it), each vertex pushed
// out or in by a hash of its direction so no two stones are alike, turned
// `yaw` about y and set at `c`. Normals are averaged off its own faces
// AFTER the lumps, so the shading follows the shape and not the sphere.
void add_stone(std::vector<PieceDef::Vertex>& v, std::vector<uint32_t>& idx, FireRng& rng,
               const float c[3], const float r[3], float yaw, float mat) {
    const int sl = 9, st = 6;
    const uint32_t base = uint32_t(v.size());
    float bump[16][16];
    for (int i = 0; i <= st; ++i)
        for (int j = 0; j < sl; ++j) bump[i][j] = rng.in(0.86f, 1.12f);
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    for (int i = 0; i <= st; ++i) {
        const float th = 3.14159265f * float(i) / float(st);
        for (int j = 0; j <= sl; ++j) {
            const float ph = 6.2831853f * float(j) / float(sl);
            // The poles and the seam share their bump, so the stone is closed.
            const float b = (i == 0 || i == st) ? 1.0f : bump[i][j % sl];
            const float lx = std::sin(th) * std::cos(ph) * r[0] * b;
            // Flatter underneath: a stone lies on its broad side.
            const float ly = std::cos(th) * r[1] * b * (std::cos(th) < 0.0f ? 0.6f : 1.0f);
            const float lz = std::sin(th) * std::sin(ph) * r[2] * b;
            PieceDef::Vertex x = {};
            x.pos[0] = c[0] + lx * cy + lz * sy;
            x.pos[1] = c[1] + ly;
            x.pos[2] = c[2] - lx * sy + lz * cy;
            x.mat = mat;
            v.push_back(x);
        }
    }
    const uint32_t row = uint32_t(sl + 1);
    const size_t first = idx.size();
    for (int i = 0; i < st; ++i)
        for (int j = 0; j < sl; ++j) {
            const uint32_t a = base + uint32_t(i) * row + uint32_t(j), b = a + 1, c2 = a + row,
                           d = c2 + 1;
            // Clockwise from outside, which is what D3D calls a front face
            // here (add_box says why).
            idx.push_back(a); idx.push_back(c2); idx.push_back(b);
            idx.push_back(b); idx.push_back(c2); idx.push_back(d);
        }
    // Smooth normals off the faces just made.
    for (size_t t = first; t + 2 < idx.size(); t += 3) {
        PieceDef::Vertex& A = v[idx[t]];
        PieceDef::Vertex& B = v[idx[t + 1]];
        PieceDef::Vertex& C = v[idx[t + 2]];
        const float e1[3] = {B.pos[0] - A.pos[0], B.pos[1] - A.pos[1], B.pos[2] - A.pos[2]};
        const float e2[3] = {C.pos[0] - A.pos[0], C.pos[1] - A.pos[1], C.pos[2] - A.pos[2]};
        // Wound clockwise from outside, so e2 x e1 points out.
        const float n[3] = {e2[1] * e1[2] - e2[2] * e1[1], e2[2] * e1[0] - e2[0] * e1[2],
                            e2[0] * e1[1] - e2[1] * e1[0]};
        for (PieceDef::Vertex* q : {&A, &B, &C})
            for (int k = 0; k < 3; ++k) q->nrm[k] += n[k];
    }
    // The seam's two columns are one vertex each: share their normals.
    for (int i = 0; i <= st; ++i) {
        PieceDef::Vertex& a = v[base + uint32_t(i) * row];
        PieceDef::Vertex& b = v[base + uint32_t(i) * row + uint32_t(sl)];
        for (int k = 0; k < 3; ++k) { const float s = a.nrm[k] + b.nrm[k]; a.nrm[k] = b.nrm[k] = s; }
    }
    for (uint32_t k = base; k < uint32_t(v.size()); ++k) {
        float* n = v[k].nrm;
        const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (l > 1e-8f) { n[0] /= l; n[1] /= l; n[2] /= l; } else { n[1] = 1.0f; }
    }
}

// A log: a `sides`-sided tube (eight unless asked) from `a` to `b` of
// radius `rad`, with its two sawn ends capped. Smooth round the tube, flat
// on the ends. A roll of straw a hand thick and two metres long wants
// sixteen: its smooth normals swing half a facet either side of the face's
// own, and at eight that is enough to show.
// ITS UV is explicit, in metres: u round the tube (the arc), v along it from
// `a`, both shifted by `uv_shift` so two logs do not wear one photograph;
// a cap's is planar across it.
void add_log(std::vector<PieceDef::Vertex>& v, std::vector<uint32_t>& idx, const float a[3],
             const float b[3], float rad, float mat = 2.0f, int sides = 8, float uv_shift = 0.0f) {
    float ax[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const float len = std::sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
    for (int k = 0; k < 3; ++k) ax[k] /= len;
    // A frame round the axis.
    float t[3] = {ax[2], 0.0f, -ax[0]};
    float tl = std::sqrt(t[0] * t[0] + t[2] * t[2]);
    if (tl < 1e-4f) { t[0] = 1.0f; t[2] = 0.0f; tl = 1.0f; }
    t[0] /= tl; t[2] /= tl;
    const float u[3] = {ax[1] * t[2] - ax[2] * t[1], ax[2] * t[0] - ax[0] * t[2],
                        ax[0] * t[1] - ax[1] * t[0]};
    const uint32_t base = uint32_t(v.size());
    for (int end = 0; end < 2; ++end)
        for (int s = 0; s <= sides; ++s) {
            const float ph = 6.2831853f * float(s) / float(sides);
            const float cx = std::cos(ph), sx = std::sin(ph);
            PieceDef::Vertex x = {};
            const float* o = end ? b : a;
            for (int k = 0; k < 3; ++k) {
                x.nrm[k] = t[k] * cx + u[k] * sx;
                x.pos[k] = o[k] + x.nrm[k] * rad;
                x.tan[k] = ax[k];
            }
            x.mat = mat;
            x.uv[0] = rad * ph + uv_shift;
            x.uv[1] = (end ? len : 0.0f) + 1.7f * uv_shift;
            v.push_back(x);
        }
    const uint32_t row = uint32_t(sides + 1);
    for (int s = 0; s < sides; ++s) {
        const uint32_t p0 = base + uint32_t(s), p1 = p0 + 1, q0 = p0 + row, q1 = q0 + 1;
        idx.push_back(p0); idx.push_back(q0); idx.push_back(p1);
        idx.push_back(p1); idx.push_back(q0); idx.push_back(q1);
    }
    // The caps: a fan each, flat, facing along the axis.
    for (int end = 0; end < 2; ++end) {
        const float sg = end ? 1.0f : -1.0f;
        const float* o = end ? b : a;
        const uint32_t cb = uint32_t(v.size());
        PieceDef::Vertex mid = {};
        for (int k = 0; k < 3; ++k) { mid.pos[k] = o[k]; mid.nrm[k] = ax[k] * sg; mid.tan[k] = ax[k]; }
        mid.mat = mat;
        mid.uv[0] = uv_shift;
        mid.uv[1] = uv_shift;
        v.push_back(mid);
        for (int s = 0; s <= sides; ++s) {
            const float ph = 6.2831853f * float(s) / float(sides);
            PieceDef::Vertex x = {};
            for (int k = 0; k < 3; ++k) {
                x.pos[k] = o[k] + (t[k] * std::cos(ph) + u[k] * std::sin(ph)) * rad;
                x.nrm[k] = ax[k] * sg;
                x.tan[k] = ax[k];
            }
            x.mat = mat;
            x.uv[0] = uv_shift + rad * std::cos(ph);
            x.uv[1] = uv_shift + rad * std::sin(ph);
            v.push_back(x);
        }
        for (int s = 0; s < sides; ++s) {
            const uint32_t p0 = cb + 1 + uint32_t(s), p1 = p0 + 1;
            if (end) { idx.push_back(cb); idx.push_back(p1); idx.push_back(p0); }
            else { idx.push_back(cb); idx.push_back(p0); idx.push_back(p1); }
        }
    }
}

void build_campfire(PieceDef& d) {
    std::vector<PieceDef::Vertex>& v = d.draw_verts;
    std::vector<uint32_t>& idx = d.draw_idx;
    FireRng rng;
    const float R = 0.5f * (std::min)(d.w, d.thickness);   // the box's own half width
    const float H = d.h;
    // THE STONES: a ring on the rim, their outer edge inside the box (the
    // widest is 0.10 x 1.12 of lump across the ring). They and the logs'
    // feet are SUNK below the foot, which is what sits a stone in the
    // ground rather than on it.
    const int stones = 11;
    const float ring = R - 0.125f;
    for (int i = 0; i < stones; ++i) {
        const float a = 6.2831853f * (float(i) + rng.in(-0.15f, 0.15f)) / float(stones);
        const float rr[3] = {rng.in(0.10f, 0.13f), rng.in(0.07f, 0.11f), rng.in(0.08f, 0.10f)};
        const float rad = ring + rng.in(-0.015f, 0.01f);
        const float c[3] = {rad * std::cos(a), rr[1] * 0.45f, rad * std::sin(a)};
        // Long side round the ring.
        add_stone(v, idx, rng, c, rr, -a + 1.5707963f, 1.0f);
    }
    // THE EMBER BED: a low dome of ash inside the ring.
    {
        const int seg = 20;
        const float br = ring - 0.06f;
        const uint32_t cb = uint32_t(v.size());
        PieceDef::Vertex mid = {};
        mid.pos[1] = 0.035f;
        mid.nrm[1] = 1.0f;
        mid.mat = 3.0f;
        v.push_back(mid);
        for (int s = 0; s <= seg; ++s) {
            const float ph = 6.2831853f * float(s) / float(seg);
            PieceDef::Vertex x = {};
            x.pos[0] = br * std::cos(ph);
            x.pos[1] = 0.005f;
            x.pos[2] = br * std::sin(ph);
            // Tilted out a little: it is a mound, not a plate.
            const float nx = 0.12f * std::cos(ph), nz = 0.12f * std::sin(ph);
            const float l = std::sqrt(nx * nx + 1.0f + nz * nz);
            x.nrm[0] = nx / l; x.nrm[1] = 1.0f / l; x.nrm[2] = nz / l;
            x.mat = 3.0f;
            v.push_back(x);
        }
        for (int s = 0; s < seg; ++s) {
            idx.push_back(cb); idx.push_back(cb + 1 + uint32_t(s)); idx.push_back(cb + 2 + uint32_t(s));
        }
    }
    // THE LOGS: a teepee leaning in, their feet on the bed and their tips
    // crossing just short of the middle, under the top of the box.
    const int logs = 5;
    const float a0 = rng.in(0.0f, 6.2831853f);
    for (int i = 0; i < logs; ++i) {
        const float a = a0 + 6.2831853f * (float(i) + rng.in(-0.12f, 0.12f)) / float(logs);
        const float rad = rng.in(0.040f, 0.055f);
        const float foot = ring - 0.08f;
        const float tip = rng.in(0.02f, 0.06f);
        const float ca = std::cos(a), sa = std::sin(a);
        const float A[3] = {foot * ca, rad * 0.9f, foot * sa};
        const float B[3] = {-tip * ca, H - rad - rng.in(0.0f, 0.05f), -tip * sa};
        add_log(v, idx, A, B, rad);
    }
}

// --- A SPIT, DRAWN (ADR-017 decision 6) --------------------------------------
// Two forked posts at the ends of its box, a bar resting in the forks, and
// four lumps of meat skewered on it -- `mat` 8 + slot, so the pixel shader
// can draw each slot from the instance's own state (empty, raw, cooked,
// burnt) and drop an empty one. The sticks are the rafters' round timber.
void build_spit(PieceDef& d) {
    std::vector<PieceDef::Vertex>& v = d.draw_verts;
    std::vector<uint32_t>& idx = d.draw_idx;
    FireRng rng;
    rng.s = 0x51A7u;
    const float x = 0.5f * d.w - 0.04f, H = d.h;
    const float bar_y = H - 0.07f;
    for (int s = -1; s <= 1; s += 2) {
        // A post, sunk into the ground, a little off upright.
        const float foot[3] = {float(s) * (x + 0.03f), -0.12f, 0.0f};
        const float fork[3] = {float(s) * x, bar_y - 0.03f, 0.0f};
        add_log(v, idx, foot, fork, 0.024f, 5.0f);
        // Its fork: two short arms either side of the bar.
        for (int a = -1; a <= 1; a += 2) {
            const float tip[3] = {float(s) * (x + 0.01f), H, float(a) * 0.045f};
            add_log(v, idx, fork, tip, 0.014f, 5.0f);
        }
    }
    // The bar, past both forks.
    const float b0[3] = {-0.5f * d.w, bar_y, 0.0f}, b1[3] = {0.5f * d.w, bar_y, 0.0f};
    add_log(v, idx, b0, b1, 0.014f, 5.0f);
    // The meat: four lumps along the middle of the bar.
    const int slots = d.cook_slots > 0 ? d.cook_slots : 4;
    for (int k = 0; k < slots; ++k) {
        const float u = slots > 1 ? float(k) / float(slots - 1) : 0.5f;
        const float c[3] = {(-0.3f + 0.6f * u) * 0.5f * d.w, bar_y - 0.01f, 0.0f};
        const float r[3] = {rng.in(0.045f, 0.055f), rng.in(0.055f, 0.07f), rng.in(0.045f, 0.055f)};
        add_stone(v, idx, rng, c, r, rng.in(0.0f, 3.0f), 8.0f + float(k));
    }
}

void add_quad_out(std::vector<PieceDef::Vertex>& v, std::vector<uint32_t>& idx, const float a[3],
                  const float b[3], const float c[3], const float d[3], const float out[3], float mat);

// A TANNING RACK: two posts a little off upright, a rail across the top and
// one low down, and a hide stretched between them -- a sheet bowed back a
// few centimetres, drawn both ways round, in a look of its own (`mat` 3.3,
// build.hlsl: the piece's colour, mottled); the posts and rails are the
// spit's plain timber (`mat` 5).
// Its box is what everything else is derived from, as a spit's is.
const float kMatHide = 3.3f;

void build_rack(PieceDef& d) {
    std::vector<PieceDef::Vertex>& v = d.draw_verts;
    std::vector<uint32_t>& idx = d.draw_idx;
    const float x = 0.5f * d.w - 0.05f, H = d.h;
    for (int s = -1; s <= 1; s += 2) {
        const float foot[3] = {float(s) * (x + 0.02f), -0.12f, 0.0f};
        const float top[3] = {float(s) * x, H, 0.0f};
        add_log(v, idx, foot, top, 0.035f, 5.0f);
    }
    const float rail_hi = H - 0.12f, rail_lo = 0.28f;
    for (float y : {rail_hi, rail_lo}) {
        const float a[3] = {-0.5f * d.w, y, 0.0f}, b[3] = {0.5f * d.w, y, 0.0f};
        add_log(v, idx, a, b, 0.025f, 5.0f);
    }
    // The hide: inset from the posts and rails, bowed back at its middle.
    const int NU = 6, NV = 8;
    const float u0 = -x + 0.09f, u1 = x - 0.09f, v0 = rail_lo + 0.08f, v1 = rail_hi - 0.08f;
    auto at = [&](int i, int j, float out[3]) {
        const float fu = float(i) / float(NU), fv = float(j) / float(NV);
        const float bow = 0.06f * std::sin(3.14159265f * fu) * std::sin(3.14159265f * fv);
        // A skin is not a rectangle: its edge wanders in a little.
        const float pinch = 0.03f * std::sin(fv * 9.0f + fu * 3.0f);
        out[0] = u0 + (u1 - u0) * fu + (i == 0 ? pinch : (i == NU ? -pinch : 0.0f));
        out[1] = v0 + (v1 - v0) * fv;
        out[2] = -bow;
    };
    for (int j = 0; j < NV; ++j)
        for (int i = 0; i < NU; ++i) {
            float a[3], b[3], c[3], e[3];
            at(i, j, a); at(i + 1, j, b); at(i + 1, j + 1, c); at(i, j + 1, e);
            const float front[3] = {0.0f, 0.0f, 1.0f}, back[3] = {0.0f, 0.0f, -1.0f};
            add_quad_out(v, idx, a, b, c, e, front, kMatHide);
            float a2[3] = {a[0], a[1], a[2] - 0.008f}, b2[3] = {b[0], b[1], b[2] - 0.008f};
            float c2[3] = {c[0], c[1], c[2] - 0.008f}, e2[3] = {e[0], e[1], e[2] - 0.008f};
            add_quad_out(v, idx, a2, b2, c2, e2, back, kMatHide);
        }
}

// --- A RAFT, DRAWN (ADR-023) ----------------------------------------------
// Shoddily roped-together logs with a leather sail: a row of logs along the
// model's z (the bow is +z), two cross poles lashed over them with rope in
// an X at every crossing, a mast stepped ahead of the middle with its yard,
// the sail let down `sail` of its four levels (rolled on the yard when it is
// stowed, and the reefed part rolled above it), and a tiller over the
// starboard quarter on a rudder post down into the water. Everything is the
// spit's plain round timber (`mat` 5); the rope and the leather are the
// hide's own branch of build.hlsl (`mat` 3.2 and 3.4). The box is the whole
// of it, mast and rudder included, so the draw's cull sphere holds the mast.
const float kMatRope = 3.2f;
const float kMatSail = 3.4f;
// A raft's DRESSED timber -- its mast, yard, poles and tiller -- against its
// logs in their bark (5): build.hlsl reads the raft's own row for it.
const float kMatTimber = 4.8f;
// ... and its LOGS, in their bark: the detail row, tiled finer than a trunk.
const float kMatLog = 5.05f;

// THE HULL: logs, cross poles and their lashing, the mast and its stays,
// the tiller and rudder over the starboard quarter (model -x).
void build_raft_hull(PieceDef& d) {
    std::vector<PieceDef::Vertex>& v = d.draw_verts;
    std::vector<uint32_t>& idx = d.draw_idx;
    FireRng rng;
    rng.s = 0x7AF7u;   // every raft the same raft
    const float W = d.w, L = d.h, r = 0.5f * d.thickness;
    int n = int(std::floor(W / d.thickness + 0.5f));
    if (n < 3) n = 3;
    // THE LOGS: uneven lengths and girths, a little out of line.
    for (int i = 0; i < n; ++i) {
        const float x = -0.5f * W + (float(i) + 0.5f) * W / float(n) + rng.in(-0.02f, 0.02f);
        const float rad = r * rng.in(0.82f, 1.0f);
        const float y = rng.in(-0.025f, 0.02f);
        const float A[3] = {x + rng.in(-0.03f, 0.03f), y, -0.5f * L - rng.in(-0.1f, 0.14f)};
        const float B[3] = {x + rng.in(-0.04f, 0.04f), y + rng.in(-0.02f, 0.02f), 0.5f * L + rng.in(-0.14f, 0.12f)};
        add_log(v, idx, A, B, rad, kMatLog, 9, rng.in(0.0f, 3.0f));
    }
    // THE CROSS POLES, a little askew, and the rope lashing each crossing.
    const float pole_y = r + 0.035f;
    for (int c = 0; c < 2; ++c) {
        const float zp = c == 0 ? -0.5f * L + 0.42f : 0.5f * L - 0.38f;
        const float skew = rng.in(-0.06f, 0.06f);
        const float A[3] = {-0.5f * W - 0.1f, pole_y, zp + skew};
        const float B[3] = {0.5f * W + 0.08f, pole_y + rng.in(-0.015f, 0.015f), zp - skew};
        add_log(v, idx, A, B, 0.05f, kMatTimber, 7, rng.in(0.0f, 3.0f));
        for (int i = 0; i < n; ++i) {
            const float x = -0.5f * W + (float(i) + 0.5f) * W / float(n);
            const float zc = zp + skew * (-2.0f * x / W);
            const float k = rng.in(0.85f, 1.15f);
            const float a0[3] = {x - 0.09f * k, r * 0.35f, zc - 0.07f};
            const float a1[3] = {x + 0.09f * k, pole_y + 0.045f, zc + 0.07f};
            const float b0[3] = {x + 0.09f * k, r * 0.35f, zc - 0.07f};
            const float b1[3] = {x - 0.09f * k, pole_y + 0.045f, zc + 0.07f};
            add_log(v, idx, a0, a1, 0.013f, kMatRope, 5);
            add_log(v, idx, b0, b1, 0.013f, kMatRope, 5);
            if (rng.next() < 0.3f) {
                const float e1[3] = {x + rng.in(-0.12f, 0.12f), r * 0.1f, zc + rng.in(0.08f, 0.2f)};
                add_log(v, idx, a1, e1, 0.01f, kMatRope, 4);
            }
        }
    }
    // THE MAST, stepped at kRaftMastZ, and its stays to the bow and the quarters.
    const float mz = kRaftMastZ;
    const float mast_top = 2.55f;
    const float foot[3] = {0.0f, r * 0.5f, mz};
    const float top[3] = {0.0f, mast_top, mz};
    add_log(v, idx, foot, top, 0.055f, kMatTimber, 8);
    {
        const float bow[3] = {0.0f, r + 0.02f, 0.5f * L - 0.12f};
        const float s1[3] = {0.5f * W - 0.12f, r + 0.02f, mz - 0.8f};
        const float s2[3] = {-0.5f * W + 0.12f, r + 0.02f, mz - 0.8f};
        const float t2[3] = {0.0f, mast_top - 0.04f, mz};
        add_log(v, idx, t2, bow, 0.008f, kMatRope, 4);
        add_log(v, idx, t2, s1, 0.008f, kMatRope, 4);
        add_log(v, idx, t2, s2, 0.008f, kMatRope, 4);
    }
    // THE TILLER AND THE RUDDER, over the starboard quarter -- model -x,
    // the raft's right as the view has it.
    {
        const float sx = -0.32f;
        const float pivot[3] = {sx, r + 0.18f, -0.5f * L - 0.08f};
        const float hand[3] = {sx + 0.04f, r + 0.32f, -0.5f * L + 0.75f};
        add_log(v, idx, pivot, hand, 0.028f, kMatTimber, 6);
        const float low[3] = {sx, -0.5f, -0.5f * L - 0.38f};
        add_log(v, idx, pivot, low, 0.04f, kMatTimber, 6);
        const float lo[3] = {sx - 0.025f, -0.62f, -0.5f * L - 0.62f};
        const float hi[3] = {sx + 0.025f, -0.12f, -0.5f * L - 0.28f};
        add_box(v, idx, lo, hi, kMatTimber);
        const float q0[3] = {sx + 0.08f, r * 0.3f, -0.5f * L + 0.02f};
        const float q1[3] = {sx - 0.06f, r + 0.12f, -0.5f * L - 0.1f};
        add_log(v, idx, q0, q1, 0.014f, kMatRope, 5);
    }
}

// THE RIG, about the mast's foot (`at`, model space of what it is drawn
// into): the yard across the masthead, what of the sail is rolled on it,
// and the sail let down `share` of its depth and bellied forward by
// `fill` (0 slack, 1 taut) -- slack it hangs nearly flat and rippled.
// Drawn apart from the hull so the yard can be BRACED round the mast.
void build_raft_rig(PieceDef& d, float share, float fill, const float at[3]) {
    std::vector<PieceDef::Vertex>& v = d.draw_verts;
    std::vector<uint32_t>& idx = d.draw_idx;
    const float W = d.w, r = 0.5f * d.thickness;
    auto P = [&](float x, float y, float z, float o[3]) { o[0] = at[0] + x; o[1] = at[1] + y; o[2] = at[2] + z; };
    const float yard_y = 2.35f;
    const float yz = 0.08f;
    const float half = 0.85f;
    {
        float A[3], B[3];
        P(-half, yard_y, yz, A);
        P(half, yard_y + 0.02f, yz, B);
        add_log(v, idx, A, B, 0.035f, kMatTimber, 7);
    }
    const float drop = 1.8f;
    if (share < 0.999f) {
        const float rr = 0.03f + 0.06f * (1.0f - share);
        float A[3], B[3];
        P(-half + 0.06f, yard_y - 0.03f - rr, yz + 0.02f, A);
        P(half - 0.06f, yard_y - 0.02f - rr, yz + 0.02f, B);
        add_log(v, idx, A, B, rr, kMatSail, 9);
    }
    if (share <= 0.0f) return;
    const float H = drop * share;
    const float vtop = yard_y - 0.05f - (share < 0.999f ? 0.06f + 0.12f * (1.0f - share) : 0.0f);
    const int NU = 8, NV = 8;
    // The belly: forward (+z, away from a wind from astern), deepest low
    // and in the middle, and up to a third of a metre when taut.
    const float belly = 0.02f + 0.32f * fill;
    const float ripple = 0.035f * (1.0f - fill) * (1.0f - fill);
    auto at_uv = [&](int i, int j, float o[3]) {
        const float fu = float(i) / float(NU), fv = float(j) / float(NV);
        const float bow = belly * std::sin(3.14159265f * fu) * (0.35f + 0.65f * std::sin(1.4f * fv + 0.2f));
        const float wob = ripple * std::sin(fv * 13.0f + fu * 5.0f) * std::sin(3.14159265f * fu);
        const float edge = 0.03f * std::sin(fv * 7.0f + fu * 2.0f);
        P((-half + 0.05f) + (2.0f * half - 0.1f) * fu + (i == 0 ? edge : (i == NU ? -edge : 0.0f)),
          vtop - H * fv * (1.0f - 0.08f * fill * std::sin(3.14159265f * fu)),
          yz + 0.05f + bow + wob, o);
    };
    for (int j = 0; j < NV; ++j)
        for (int i = 0; i < NU; ++i) {
            float a[3], b[3], c[3], e[3];
            at_uv(i, j, a); at_uv(i + 1, j, b); at_uv(i + 1, j + 1, c); at_uv(i, j + 1, e);
            const float front[3] = {0.0f, 0.0f, 1.0f}, back[3] = {0.0f, 0.0f, -1.0f};
            add_quad_out(v, idx, a, b, c, e, front, kMatSail);
            float a2[3] = {a[0], a[1], a[2] - 0.01f}, b2[3] = {b[0], b[1], b[2] - 0.01f};
            float c2[3] = {c[0], c[1], c[2] - 0.01f}, e2[3] = {e[0], e[1], e[2] - 0.01f};
            add_quad_out(v, idx, a2, b2, c2, e2, back, kMatSail);
        }
    // Its sheets, from the foot's corners down to the deck aft of the mast.
    float fl[3], fr[3], dl[3], dr[3];
    at_uv(0, NV, fl);
    at_uv(NU, NV, fr);
    P(-0.5f * W + 0.2f, r + 0.05f - at[1], -0.85f, dl);
    P(0.5f * W - 0.2f, r + 0.05f - at[1], -0.85f, dr);
    add_log(v, idx, fl, dl, 0.008f, kMatRope, 4);
    add_log(v, idx, fr, dr, 0.008f, kMatRope, 4);
}

void build_raft(PieceDef& d) {
    const float mast[3] = {0.0f, 0.0f, kRaftMastZ};
    const float origin[3] = {0.0f, 0.0f, 0.0f};
    const float share = d.vessel.sail_levels[d.sail < 0 ? 0 : (d.sail > 3 ? 3 : d.sail)];
    const float fill = float(d.fill) / float(PieceDef::kRigFills - 1);
    switch (d.vessel_part) {
        case PieceDef::VesselPart::Whole: build_raft_hull(d); build_raft_rig(d, 0.0f, 0.0f, mast); break;
        case PieceDef::VesselPart::Hull: build_raft_hull(d); break;
        case PieceDef::VesselPart::Rig: build_raft_rig(d, share, fill, origin); break;
    }
}

// A quad of the DRAWN mesh, wound to face `out` whatever order the corners
// come in: CLOCKWISE seen from outside is what D3D calls front here (add_box
// says why), which for a triangle (A, B, C) means (C - A) x (B - A) points
// out. One flat normal, the face's own.
// A TRIANGLE is a quad whose last two corners coincide: its second triangle
// has no area and rasterises nothing.
void add_quad_out(std::vector<PieceDef::Vertex>& v, std::vector<uint32_t>& idx, const float a[3],
                  const float b[3], const float c[3], const float d[3], const float out[3], float mat) {
    const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const float e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
    float n[3] = {e2[1] * e1[2] - e2[2] * e1[1], e2[2] * e1[0] - e2[0] * e1[2],
                  e2[0] * e1[1] - e2[1] * e1[0]};
    // A CORNER CAN COLLAPSE: a thatch bundle clipped at a hip line is a
    // triangle when its butt reaches the line, and (a, b, c) is then a
    // line. The other diagonal's triangle still has the face's normal.
    if (n[0] * n[0] + n[1] * n[1] + n[2] * n[2] < 1e-14f) {
        const float f1[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        const float f2[3] = {d[0] - a[0], d[1] - a[1], d[2] - a[2]};
        n[0] = f2[1] * f1[2] - f2[2] * f1[1];
        n[1] = f2[2] * f1[0] - f2[0] * f1[2];
        n[2] = f2[0] * f1[1] - f2[1] * f1[0];
    }
    const bool flip = n[0] * out[0] + n[1] * out[1] + n[2] * out[2] < 0.0f;
    if (flip) for (int k = 0; k < 3; ++k) n[k] = -n[k];
    const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (l < 1e-9f) return;
    for (int k = 0; k < 3; ++k) n[k] /= l;
    const uint32_t base = uint32_t(v.size());
    for (const float* p : {a, b, c, d}) {
        PieceDef::Vertex x = {};
        for (int k = 0; k < 3; ++k) { x.pos[k] = p[k]; x.nrm[k] = n[k]; }
        x.mat = mat;
        // A sheet's UV: across it and down it, in the model's x and y.
        x.uv[0] = p[0];
        x.uv[1] = -p[1];
        v.push_back(x);
    }
    if (!flip) {
        idx.push_back(base); idx.push_back(base + 1); idx.push_back(base + 2);
        idx.push_back(base); idx.push_back(base + 2); idx.push_back(base + 3);
    } else {
        idx.push_back(base); idx.push_back(base + 2); idx.push_back(base + 1);
        idx.push_back(base); idx.push_back(base + 3); idx.push_back(base + 2);
    }
}

// A PRISM: a convex polygon in the model's xy plane, `n` corners in either
// order, run from z0 to z1. Its two caps and one quad per edge, each wound
// to face away from the polygon's middle -- a gable's triangle and its beam.
// `skip` is an edge index (from corner `skip` to the next) to leave out,
// -1 for none: the gable's top edge, under the beam that covers it.
void add_prism_xy(std::vector<PieceDef::Vertex>& v, std::vector<uint32_t>& idx,
                  const float (*poly)[2], int n, float z0, float z1, float mat, int skip = -1) {
    float cx = 0.0f, cy = 0.0f;
    for (int i = 0; i < n; ++i) { cx += poly[i][0]; cy += poly[i][1]; }
    cx /= float(n); cy /= float(n);
    const float fz[3] = {0, 0, 1}, bz[3] = {0, 0, -1};
    float f[4][3], b[4][3];
    for (int i = 0; i < n; ++i) {
        f[i][0] = b[i][0] = poly[i][0];
        f[i][1] = b[i][1] = poly[i][1];
        f[i][2] = z1;
        b[i][2] = z0;
    }
    if (n == 3) {
        add_quad_out(v, idx, f[0], f[1], f[2], f[2], fz, mat);
        add_quad_out(v, idx, b[0], b[1], b[2], b[2], bz, mat);
    } else {
        add_quad_out(v, idx, f[0], f[1], f[2], f[3], fz, mat);
        add_quad_out(v, idx, b[0], b[1], b[2], b[3], bz, mat);
    }
    for (int i = 0; i < n; ++i) {
        if (i == skip) continue;
        const int j = (i + 1) % n;
        const float mx = 0.5f * (poly[i][0] + poly[j][0]) - cx;
        const float my = 0.5f * (poly[i][1] + poly[j][1]) - cy;
        const float ex = poly[j][0] - poly[i][0], ey = poly[j][1] - poly[i][1];
        float out[3] = {ey, -ex, 0.0f};
        if (out[0] * mx + out[1] * my < 0.0f) { out[0] = -out[0]; out[1] = -out[1]; }
        add_quad_out(v, idx, b[i], b[j], f[j], f[i], out, mat);
    }
}

// A BOX SHEARED ALONG z: its top surface runs from (z0, y0) to (z1, y1) and
// its underside is `depth` vertically below, which is how a pitched piece's
// thickness is measured here (a roof's plate says why). Six quads, wound
// from the outward direction each one faces.
void add_sheared(std::vector<PieceDef::Vertex>& v, std::vector<uint32_t>& idx, float x0, float x1,
                 float z0, float z1, float y0, float y1, float depth, float mat) {
    const float t[4][3] = {{x0, y0, z0}, {x1, y0, z0}, {x1, y1, z1}, {x0, y1, z1}};
    float b[4][3];
    for (int i = 0; i < 4; ++i) {
        b[i][0] = t[i][0];
        b[i][1] = t[i][1] - depth;
        b[i][2] = t[i][2];
    }
    const float up[3] = {0, 1, 0}, dn[3] = {0, -1, 0};
    const float px[3] = {1, 0, 0}, nx[3] = {-1, 0, 0};
    const float pz[3] = {0, 0, 1}, nz[3] = {0, 0, -1};
    add_quad_out(v, idx, t[0], t[1], t[2], t[3], up, mat);
    add_quad_out(v, idx, b[3], b[2], b[1], b[0], dn, mat);
    add_quad_out(v, idx, b[0], b[1], t[1], t[0], nz, mat);
    add_quad_out(v, idx, t[3], t[2], b[2], b[3], pz, mat);
    add_quad_out(v, idx, b[3], b[0], t[0], t[3], nx, mat);
    add_quad_out(v, idx, b[1], b[2], t[2], t[1], px, mat);
}

// --- A STAIR: ITS STEPS, ITS JOINERY AND WHAT IT IS COLLIDED AS -----------
// Model space is the roof's: x across, z the PLAN run from the foot at z0
// to the head at z1, y up from the foot. The plate `d.verts` already holds
// runs from (z0, 0) to (z1, rise), so step i's tread sits at i x riser and
// the plate's own top surface under it is at (i - 1) x riser -- the steps
// sit ON the plate by construction and nothing has to be measured twice.
void build_stair(PieceDef& d) {
    const float rise = d.rise > 0.0f ? d.rise : d.h;
    const int n = d.steps > 0 ? d.steps : 1;
    const float r = rise / float(n), t = d.h / float(n);
    const float x0 = -0.5f * d.w, x1 = 0.5f * d.w, z0 = -0.5f * d.h;
    const float slen = std::sqrt(rise * rise + d.h * d.h);
    const float drop = d.thickness * slen / d.h;     // the plate's VERTICAL thickness

    // --- what is DRAWN: the plate as the mesh has it (its soffit and its
    // rims), then the joinery over it.
    std::vector<PieceDef::Vertex>& v = d.draw_verts;
    std::vector<uint32_t>& idx = d.draw_idx;
    for (const PieceDef::Vertex& x : d.verts) v.push_back(x);
    for (uint32_t k : d.idx) idx.push_back(k);
    // The steps run the FULL width and a carriage board covers each end of
    // them, standing a centimetre PROUD -- the wall brace's trick in
    // reverse. A step's end face and the plate's own side are then
    // coplanar, which is a z-fight waiting for a camera angle, and it
    // never shows because the board in front of them always wins.
    const float xi0 = x0, xi1 = x1;
    for (int i = 1; i <= n; ++i) {
        const float ty = float(i) * r;               // the tread's own surface
        const float zf = z0 + float(i - 1) * t;      // its front, where the riser is
        const float zb = z0 + float(i) * t;
        const float tlo[3] = {xi0, ty - kStairTread, zf - kStairNosing};
        const float thi[3] = {xi1, ty, zb};
        add_box(v, idx, tlo, thi, kMatStep);
        // The riser, SET BACK under the nosing -- the shadow line that
        // overhang draws is most of what says "stair" at a distance -- and
        // run a little low so it is buried in the plate rather than
        // meeting it exactly.
        const float rlo[3] = {xi0, ty - r - 0.03f, zf};
        const float rhi[3] = {xi1, ty - kStairTread, zf + kStairRiserT};
        add_box(v, idx, rlo, rhi, kMatStep);
    }
    // THE CARRIAGE BOARDS: one down each side, running the whole flight
    // with its top edge on the PLATE's own top surface, so the steps sit
    // ON it and their sawtooth ends show above it.
    //
    // A CLOSED STRINGER WAS BUILT FIRST and is the reason this one is not:
    // with its top edge on the NOSING line it covers the step ends
    // completely, which is what a joiner does and what a stair in a house
    // looks like -- and from the side the whole piece then reads as a
    // plain sloping board with no stair in it at all. Open, every step is
    // in the silhouette from any angle. Nothing here stands above the
    // walking surface either way, so the hull owes it nothing.
    for (int side = 0; side < 2; ++side) {
        const float sx0 = side ? x1 + kStairProud - kStairString : x0 - kStairProud;
        const float sx1 = side ? x1 + kStairProud : x0 - kStairProud + kStairString;
        add_sheared(v, idx, sx0, sx1, z0, z0 + d.h, 0.0f, rise, drop + kStairHang, kMatString);
    }

    // --- what it is COLLIDED as: the plate, and a box per STEP, each
    // running the FULL width (no gap at the sides to catch a foot) from
    // inside the plate up to its tread. The nosings are left out on
    // purpose: an overhang is something for a capsule to snag on.
    std::vector<PieceDef::Vertex>& cv = d.collide_verts;
    std::vector<uint32_t>& ci = d.collide_idx;
    for (const PieceDef::Vertex& x : d.verts) cv.push_back(x);
    for (uint32_t k : d.idx) ci.push_back(k);
    for (int i = 1; i <= n; ++i) {
        const float lo[3] = {x0, float(i) * r - r - drop, z0 + float(i - 1) * t};
        const float hi[3] = {x1, float(i) * r, z0 + float(i) * t};
        add_box(cv, ci, lo, hi);
    }
}

// --- A WALL'S BRACES, DRAWN ------------------------------------------------
// The wall as the box mesh has it, then two RAILS laid across its inside
// face -- the -z one, which is the side the outside face is NOT -- each
// running the full width so two walls butted together make one unbroken
// rail, and each standing kBraceProud off the planking.
//
// It sinks kBraceBite INTO the wall rather than sitting exactly on it: a
// rail's back face would otherwise be coplanar with the face it is laid
// on, and two coplanar quads are a z-fight waiting for a camera angle.
//
// Nothing else in the layer is told. The hull is built from `verts`, the
// lightmap's faces are the box's six quads, the snap lattice and the GI
// box come from `lo`/`hi`: a rail is DRAWN, as a campfire's logs and a
// thatched roof's straw are, so a 4 cm fillet cannot move a join, trip a
// player or change what a room keeps of the sky.
void build_braces(PieceDef& d) {
    std::vector<PieceDef::Vertex>& v = d.draw_verts;
    std::vector<uint32_t>& idx = d.draw_idx;
    for (const PieceDef::Vertex& x : d.verts) v.push_back(x);
    for (uint32_t k : d.idx) idx.push_back(k);
    const float zi = -0.5f * d.thickness + kBraceBite;
    const float zo = -0.5f * d.thickness - kBraceProud;
    for (int r = 0; r < 2; ++r) {
        const float cy = r == 0 ? kBraceRise : d.h - kBraceRise;
        const float lo[3] = {-0.5f * d.w, cy - 0.5f * kBraceDeep, zo};
        const float hi[3] = {0.5f * d.w, cy + 0.5f * kBraceDeep, zi};
        add_box(v, idx, lo, hi, kMatBrace);
    }
}

// --- A THATCHED ROOF, DRAWN -----------------------------------------------
// The plate as it is (boards underneath, its rims), then COURSES of thatch
// laid over it from the eave up, each a row of bundles whose lower edge --
// the butt -- stands `cover_thickness` proud and whose upper end tapers onto
// the plate under the next course, which is what gives a real thatch its
// stepped layers. The bundles are cut at random widths and their butts set
// a few centimetres up or down the slope, so the edge is ragged and the
// rows are staggered; the first course hangs a little past the eave. Under
// the plate, round RAFTERS run up the slope on the 1 m lattice, so two roofs
// side by side keep a pole every metre.
//
// All of it is in a SLOPE'S OWN FRAME: `a` along the eave, `s` up the slope
// from it and `q` proud of the plate, so the pitch is a parameter here as it
// is everywhere else -- and so is which way the slope faces, which is what
// lets one function lay a straight roof, both sides of a ridge cap and both
// triangles of a hip or a valley.
struct Slope {
    float o[3], A[3], U[3], N[3];
    float slen;   // how far up the slope the plate runs from its eave
    void at(float a, float s, float q, float out[3]) const {
        for (int k = 0; k < 3; ++k) out[k] = o[k] + A[k] * a + U[k] * s + N[k] * q;
    }
};
// WHAT OF THE EAVE THE SLOPE COVERS, `s` up it: [lo(s), hi(s)] in `a`. Both
// are constant on a straight roof; on a hip or a valley one of them is the
// diagonal, which is a straight line in (a, s), so a line is all this is.
struct Clip {
    float lo0, lo1, hi0, hi1;
    float lo(float s) const { return lo0 + lo1 * s; }
    float hi(float s) const { return hi0 + hi1 * s; }
    // `a` clamped into the slope at s. Where the slope has closed to nothing
    // -- above a hip's apex -- every corner lands on one point, and the quads
    // made of them have no area and are dropped by add_quad_out.
    float clamp(float a, float s) const {
        const float l = lo(s), h = hi(s);
        if (l >= h) return l;
        return (std::min)(h, (std::max)(l, a));
    }
};

void lay_thatch(std::vector<PieceDef::Vertex>& v, std::vector<uint32_t>& idx, FireRng& rng,
                const Slope& sl, const Clip& cl, float e, float tc) {
    const float overhang = 0.14f;
    const float tail_q = 0.012f;
    const float under[3] = {-sl.N[0], -sl.N[1], -sl.N[2]};
    // A BUNDLE'S PROFILE along the slope, in (s, q) -- how far up from its
    // butt, how far proud of the plate -- swept across its width with its
    // middle CROWNED higher than its edges. The butt is a rounded nose: the
    // straw is tucked in at the bottom, bulges, and rolls over onto the top,
    // which is what reads as a bundle rather than a sawn slab.
    struct Pt { float s, q; };
    for (int k = 0;; ++k) {
        const float sb = -overhang + float(k) * e;
        if (sb > sl.slen - 0.4f * e) break;
        // The widest this course gets anywhere along it: bundles are laid
        // across that, and each corner is clamped into the slope on its own
        // row. On a straight roof both ends are the edges, as they were.
        const float s_lo = sb - 0.05f, s_hi = sb + 1.3f * e;
        const float x0 = (std::min)(cl.lo(s_lo), cl.lo(s_hi));
        const float x1 = (std::max)(cl.hi(s_lo), cl.hi(s_hi));
        float xa = x0;
        while (xa < x1 - 1e-4f) {
            float xb = xa + rng.in(0.18f, 0.34f);
            if (xb > x1 - 0.09f) xb = x1;
            const float s_b = sb + rng.in(-0.022f, 0.022f);
            // The taper is short enough that the course below is still low
            // where this one's butt stands: at 2.6 courses long the step
            // showed four centimetres of its sixteen and read as shingles.
            const float s_t = (std::min)(sl.slen, s_b + 1.3f * e);
            const float th = tc * rng.in(0.9f, 1.1f);
            const Pt prof[5] = {{s_b + 0.03f, 0.0f},
                                {s_b - 0.012f, 0.45f * th},
                                {s_b + 0.02f, 0.88f * th},
                                {s_b + 0.13f, th},
                                {s_t, tail_q}};
            const float xm = 0.5f * (xa + xb);
            const float xs[3] = {xa, xm, xb};
            // Barely crowned: a course is one band with a wavy edge, not a
            // row of tiles -- at 0.72 at the edges it read as scales.
            const float crown[3] = {0.93f, 1.0f, 0.93f};
            float pt[3][5][3];
            float xr[3][5];
            for (int c = 0; c < 3; ++c)
                for (int r = 0; r < 5; ++r) {
                    xr[c][r] = cl.clamp(xs[c], prof[r].s);
                    sl.at(xr[c][r], prof[r].s, r == 4 ? prof[r].q : prof[r].q * crown[c], pt[c][r]);
                }
            for (int r = 0; r < 4; ++r) {
                // Outward is the profile's own normal, (-dq, ds) in (s, q).
                const float ds = prof[r + 1].s - prof[r].s, dq = prof[r + 1].q - prof[r].q;
                float out[3];
                for (int kk = 0; kk < 3; ++kk) out[kk] = sl.U[kk] * -dq + sl.N[kk] * ds;
                for (int c = 0; c < 2; ++c)
                    add_quad_out(v, idx, pt[c][r], pt[c + 1][r], pt[c + 1][r + 1], pt[c][r + 1], out, 4.0f);
            }
            // The two sides, down to the plate, where a bundle stands
            // proud of the one beside it.
            for (int c = 0; c < 3; c += 2) {
                float out[3];
                for (int kk = 0; kk < 3; ++kk) out[kk] = c == 0 ? -sl.A[kk] : sl.A[kk];
                for (int r = 0; r < 4; ++r) {
                    float b0[3], b1[3];
                    sl.at(xr[c][r], prof[r].s, 0.0f, b0);
                    sl.at(xr[c][r + 1], prof[r + 1].s, 0.0f, b1);
                    add_quad_out(v, idx, pt[c][r], pt[c][r + 1], b1, b0, out, 4.0f);
                }
            }
            // THE FRINGE: the straw's ends sticking out past the butt, a card
            // cut into strands of their own lengths in the pixel shader (mat
            // 6, and the fraction of mat is how far out along the card: 6 at
            // its root, 6.99 at its tip). Both windings, since it is seen
            // from above and below.
            {
                const float hang = 0.065f + 0.02f * rng.next();
                float f0[3], f1[3], g0[3], g1[3];
                // From the roll at the top of the butt, sticking OUT down the
                // slope over the course below and drooping a little: hung
                // straight down it was buried in that course.
                const float sf = prof[2].s, sg = prof[2].s - hang - 0.03f;
                sl.at(cl.clamp(xa, sf), sf, 0.85f * th, f0);
                sl.at(cl.clamp(xb, sf), sf, 0.85f * th, f1);
                sl.at(cl.clamp(xa, sg), sg, 0.85f * th - 0.35f * hang, g0);
                sl.at(cl.clamp(xb, sg), sg, 0.85f * th - 0.35f * hang, g1);
                const float ds_out[3] = {-sl.U[0], -sl.U[1], -sl.U[2]};
                const float us_out[3] = {sl.U[0], sl.U[1], sl.U[2]};
                const size_t first = v.size();
                add_quad_out(v, idx, f0, f1, g1, g0, ds_out, 6.0f);
                add_quad_out(v, idx, f0, f1, g1, g0, us_out, 6.0f);
                // The corners are f0 f1 g1 g0 in that order in each quad:
                // the tip pair is the last two.
                for (size_t q = first; q + 3 < v.size(); q += 4) {
                    v[q + 2].mat = 6.99f;
                    v[q + 3].mat = 6.99f;
                    // Lit as the slope is: the card lies almost along it, and
                    // lit as facing down the slope it came out nearly black.
                    for (size_t c = 0; c < 4; ++c)
                        for (int kk = 0; kk < 3; ++kk) v[q + c].nrm[kk] = sl.N[kk];
                }
            }
            // The underside shows only where it hangs past the eave.
            if (k == 0) {
                float b0[3], b1[3], t0[3], t1[3];
                // Only past the eave: further up it would lie on the plate.
                const float s_u = (std::min)(s_t, 0.0f);
                sl.at(cl.clamp(xa, prof[0].s), prof[0].s, 0.0f, b0);
                sl.at(cl.clamp(xb, prof[0].s), prof[0].s, 0.0f, b1);
                sl.at(cl.clamp(xa, s_u), s_u, 0.0f, t0);
                sl.at(cl.clamp(xb, s_u), s_u, 0.0f, t1);
                add_quad_out(v, idx, b0, b1, t1, t0, under, 4.0f);
            }
            xa = xb;
        }
    }
}

// THE RAFTERS: round poles up the slope on the 1 m lattice from `a0`, half
// sunk into the plate's underside, each running as far up the slope as the
// clip lets it -- from the eave to the hip line on a hip, from the valley
// line to the ridge on a valley.
void lay_rafters(std::vector<PieceDef::Vertex>& v, std::vector<uint32_t>& idx, const Slope& sl,
                 const Clip& cl, float a0, float a1, float t) {
    const float rr = 0.06f;
    for (float x = a0 + 0.5f; x < a1 - 1e-3f; x += 1.0f) {
        // The s over which lo(s) <= x <= hi(s), inside [0, slen]: each bound
        // is a line in s, so each is a half-line of s or all of it.
        float s0 = 0.0f, s1 = sl.slen;
        if (cl.lo1 > 1e-6f) s1 = (std::min)(s1, (x - cl.lo0) / cl.lo1);
        else if (cl.lo1 < -1e-6f) s0 = (std::max)(s0, (x - cl.lo0) / cl.lo1);
        else if (x < cl.lo0) continue;
        if (cl.hi1 > 1e-6f) s0 = (std::max)(s0, (x - cl.hi0) / cl.hi1);
        else if (cl.hi1 < -1e-6f) s1 = (std::min)(s1, (x - cl.hi0) / cl.hi1);
        else if (x > cl.hi0) continue;
        if (s1 - s0 < 0.15f) continue;
        float a[3], b[3];
        sl.at(x, s0, -t, a);
        sl.at(x, s1, -t, b);
        add_log(v, idx, a, b, rr, 5.0f);
    }
}

void build_thatch(PieceDef& d) {
    std::vector<PieceDef::Vertex>& v = d.draw_verts;
    std::vector<uint32_t>& idx = d.draw_idx;
    // The plate, as the box mesh has it, shaded as wood (mat 0).
    for (const PieceDef::Vertex& x : d.verts) v.push_back(x);
    for (uint32_t k : d.idx) idx.push_back(k);
    const float rise = d.rise > 0.0f ? d.rise : d.h;
    const float slen = std::sqrt(rise * rise + d.h * d.h);
    Slope sl = {{0.0f, 0.0f, -0.5f * d.h}, {1.0f, 0.0f, 0.0f},
                {0.0f, rise / slen, d.h / slen}, {0.0f, d.h / slen, -rise / slen}, slen};
    // The same bundles on every roof of a size, different between sizes.
    FireRng rng;
    rng.s ^= uint32_t(d.w * 1000.0f) * 2654435761u ^ uint32_t(slen * 1000.0f) * 40503u;
    // Past the eave, and a little past each side: a covered roof's straw
    // hangs over its own edges, and where two roofs meet side by side the
    // overlap is one more layer, as it is on a real roof.
    const float side = 0.04f;
    const float x0 = -0.5f * d.w - side, x1 = 0.5f * d.w + side;
    const Clip cl = {x0, 0.0f, x1, 0.0f};
    lay_thatch(v, idx, rng, sl, cl, d.cover_course, d.cover_thickness);
    lay_rafters(v, idx, sl, cl, x0, x1, d.thickness);
}

// --- THE PLATE FACES THE LIGHTMAP IS MADE OF ------------------------------
// One face of `d.verts`: the parallelogram o, o + u, o + u + w, o + w, its
// uv running along u and then w (piece_table.h's Face), its normal `n`. The
// pieces below make a TRIANGLE a face this way too -- its right angle at o,
// its legs u and w -- and the half of the parallelogram past the hypotenuse
// is texels nobody reads: a drawn triangle projects onto the face it lies
// on, and the trace takes a texel's point as o + u s + w t (build_lightmap),
// so the two agree wherever the triangle is.
void lm_face(PieceDef& d, const float o[3], const float u[3], const float w[3], const float n[3]) {
    const uint32_t base = uint32_t(d.verts.size());
    for (int c = 0; c < 4; ++c) {
        PieceDef::Vertex x = {};
        const float su = (c == 1 || c == 2) ? 1.0f : 0.0f;
        const float sw = (c >= 2) ? 1.0f : 0.0f;
        for (int k = 0; k < 3; ++k) {
            x.pos[k] = o[k] + u[k] * su + w[k] * sw;
            x.nrm[k] = n[k];
        }
        d.verts.push_back(x);
    }
    d.idx.push_back(base); d.idx.push_back(base + 1); d.idx.push_back(base + 2);
    d.idx.push_back(base); d.idx.push_back(base + 2); d.idx.push_back(base + 3);
}

// A strip of the plate as a GI part, pitched up `U`: the plan rectangle
// [ax0, ax1] across x [sx0, sx1] up the slope, said in the slope's frame.
// `cy, sy` turn the part so its yawed z runs up the slope's plan direction.
GiPart plate_part(const Slope& sl, float a0, float a1, float s0, float s1, float t, float drop,
                  float cy, float sy) {
    GiPart p;
    float c[3];
    sl.at(0.5f * (a0 + a1), 0.5f * (s0 + s1), 0.0f, c);
    p.c[0] = c[0];
    p.c[1] = c[1] - 0.5f * drop;       // the mid-surface, a vertical half-drop down
    p.c[2] = c[2];
    p.h[0] = 0.5f * std::fabs(a1 - a0);
    p.h[1] = 0.5f * t;                 // square to the plate, not vertical
    p.h[2] = 0.5f * std::fabs(s1 - s0);
    p.cy = cy;
    p.sy = sy;
    const float run = std::sqrt(sl.U[0] * sl.U[0] + sl.U[2] * sl.U[2]);
    p.cp = run;
    p.sp = sl.U[1];
    return p;
}

// --- A GABLE ---------------------------------------------------------------
// A wall cut to a roof's pitch: a right triangle w across and h up, low at
// -x and high at +x, so it stands under one roof plate turned a quarter
// round and a pair of them, the second turned half round, closes the end of
// a ridge. Both faces are the same boards and nothing on it says which side
// is which, so that half turn shows nothing it should not.
//
// THREE SHAPES FROM ONE SET OF NUMBERS, as a stair is: the triangle is what
// it collides as, five parallelograms are its lightmap, a staircase of
// strips is what the light sees, and what is DRAWN is the triangle with a
// timber laid along its top edge.
void build_gable(PieceDef& d) {
    const float w = d.w, h = d.h, t = d.thickness;
    const float x0 = -0.5f * w, x1 = 0.5f * w, zb = -0.5f * t, zf = 0.5f * t;
    const float slen = std::sqrt(w * w + h * h);
    // The lightmap: front and back (triangles, their right angle at the
    // tall end's foot), the foot, the tall end and the sloping top.
    {
        const float o0[3] = {x1, 0.0f, zf}, o1[3] = {x1, 0.0f, zb};
        const float uw[3] = {-w, 0.0f, 0.0f}, vh[3] = {0.0f, h, 0.0f};
        const float nf[3] = {0, 0, 1}, nb[3] = {0, 0, -1};
        lm_face(d, o0, uw, vh, nf);
        lm_face(d, o1, uw, vh, nb);
        const float ob[3] = {x0, 0.0f, zb}, ub[3] = {w, 0.0f, 0.0f}, wt[3] = {0.0f, 0.0f, t};
        const float ny[3] = {0, -1, 0};
        lm_face(d, ob, ub, wt, ny);
        const float oe[3] = {x1, 0.0f, zb}, ue[3] = {0.0f, h, 0.0f}, nx[3] = {1, 0, 0};
        lm_face(d, oe, ue, wt, nx);
        const float os[3] = {x0, 0.0f, zb}, us[3] = {w, h, 0.0f};
        const float ns[3] = {-h / slen, w / slen, 0.0f};
        lm_face(d, os, us, wt, ns);
    }
    d.lo[0] = x0; d.lo[1] = 0.0f; d.lo[2] = zb;
    d.hi[0] = x1; d.hi[1] = h;    d.hi[2] = zf;
    const float tri[3][2] = {{x0, 0.0f}, {x1, 0.0f}, {x1, h}};
    // COLLIDED as the triangle, closed.
    add_prism_xy(d.collide_verts, d.collide_idx, tri, 3, zb, zf, 0.0f);
    // DRAWN as the triangle without its top edge -- the beam lies on that
    // and covers it, and two faces in one plane are a z-fight -- and then
    // the beam: its top is the top edge, its depth square to the slope is
    // kGableBeamDeep, and its foot is cut level at the gable's own foot
    // rather than dipping into the wall under it.
    add_prism_xy(d.draw_verts, d.draw_idx, tri, 3, zb, zf, 0.0f, 2);
    {
        const float bd = (std::min)(0.8f * h, kGableBeamDeep * slen / w);   // vertical
        const float xa = x0 + bd * w / h;
        const float beam[4][2] = {{x0, 0.0f}, {x1, h}, {x1, h - bd}, {xa, 0.0f}};
        add_prism_xy(d.draw_verts, d.draw_idx, beam, 4, zb - kGableBeamProud,
                     zf + kGableBeamProud, kMatGableBeam);
    }
    // THE LIGHT'S STRIPS, cut at their middle height: the area is exact,
    // and the sliver each leaves under the top edge is h / 16 -- inside the
    // roof plate that edge carries.
    for (int i = 0; i < kGableStrips; ++i) {
        const float xa = x0 + w * float(i) / float(kGableStrips);
        const float xb = x0 + w * float(i + 1) / float(kGableStrips);
        const float hm = h * (0.5f * (xa + xb) - x0) / w;
        GiPart p;
        p.c[0] = 0.5f * (xa + xb);
        p.c[1] = 0.5f * hm;
        p.c[2] = 0.0f;
        p.h[0] = 0.5f * (xb - xa);
        p.h[1] = 0.5f * hm;
        p.h[2] = 0.5f * t;
        d.gi_parts.push_back(p);
    }
}

// --- A RIDGE CAP -----------------------------------------------------------
// Two short plates meeting at a peak: w along the ridge, h of plan across
// it -- half each side -- and `rise` from its eaves to the peak, which is a
// roof's pitch when it is h / 2 over each half. Where two runs of roof stop
// short of each other, the gap between their ridges is what this closes:
// its eaves land on their ridges and it carries the pitch on up.
void build_cap(PieceDef& d) {
    const float w = d.w, hd = 0.5f * d.h, t = d.thickness;
    const float r = d.rise > 0.0f ? d.rise : hd;
    const float sl = std::sqrt(r * r + hd * hd);
    const float drop = t * sl / hd;
    const float x0 = -0.5f * w, x1 = 0.5f * w;
    const float nA[3] = {0.0f, hd / sl, -r / sl}, nB[3] = {0.0f, hd / sl, r / sl};
    const float dA[3] = {-nA[0], -nA[1], -nA[2]}, dB[3] = {-nB[0], -nB[1], -nB[2]};
    // The lightmap: each slope's top and underside, exact rectangles.
    {
        const float oA[3] = {x0, 0.0f, -hd}, uA[3] = {w, 0.0f, 0.0f}, wA[3] = {0.0f, r, hd};
        const float oB[3] = {x1, 0.0f, hd}, uB[3] = {-w, 0.0f, 0.0f}, wB[3] = {0.0f, r, -hd};
        const float oA2[3] = {x0, -drop, -hd}, oB2[3] = {x1, -drop, hd};
        lm_face(d, oA, uA, wA, nA);
        lm_face(d, oB, uB, wB, nB);
        lm_face(d, oA2, uA, wA, dA);
        lm_face(d, oB2, uB, wB, dB);
    }
    d.lo[0] = x0; d.lo[1] = -drop; d.lo[2] = -hd;
    d.hi[0] = x1; d.hi[1] = r;     d.hi[2] = hd;
    // The plate, closed: the four faces, the two eave rims and two chevron
    // ends. What it collides as, and the wood under the thatch.
    std::vector<PieceDef::Vertex>& cv = d.collide_verts;
    std::vector<uint32_t>& ci = d.collide_idx;
    for (size_t f = 0; f < 4; ++f) {
        const PieceDef::Vertex* q = &d.verts[f * 4];
        add_quad_out(cv, ci, q[0].pos, q[1].pos, q[2].pos, q[3].pos, q[0].nrm, 0.0f);
    }
    for (int sd = 0; sd < 2; ++sd) {
        const float z = sd ? hd : -hd;
        const float a[3] = {x0, 0.0f, z}, b[3] = {x1, 0.0f, z};
        const float c[3] = {x1, -drop, z}, e[3] = {x0, -drop, z};
        const float out[3] = {0.0f, 0.0f, sd ? 1.0f : -1.0f};
        add_quad_out(cv, ci, a, b, c, e, out, 0.0f);
    }
    for (int sd = 0; sd < 2; ++sd) {
        const float x = sd ? x1 : x0;
        const float out[3] = {sd ? 1.0f : -1.0f, 0.0f, 0.0f};
        for (int half = 0; half < 2; ++half) {
            const float z = half ? hd : -hd;
            const float a[3] = {x, 0.0f, z}, b[3] = {x, r, 0.0f};
            const float c[3] = {x, r - drop, 0.0f}, e[3] = {x, -drop, z};
            add_quad_out(cv, ci, a, b, c, e, out, 0.0f);
        }
    }
    d.draw_verts = cv;
    d.draw_idx = ci;
    // Each slope's frame: its eave, along the ridge, and up to the peak.
    const Slope sA = {{0.0f, 0.0f, -hd}, {1.0f, 0.0f, 0.0f}, {0.0f, r / sl, hd / sl},
                      {nA[0], nA[1], nA[2]}, sl};
    const Slope sB = {{0.0f, 0.0f, hd}, {-1.0f, 0.0f, 0.0f}, {0.0f, r / sl, -hd / sl},
                      {nB[0], nB[1], nB[2]}, sl};
    // THE LIGHT'S PLATES: two, exactly, the second turned half round.
    d.gi_parts.push_back(plate_part(sA, x0, x1, 0.0f, sl, t, drop, 1.0f, 0.0f));
    d.gi_parts.push_back(plate_part(sB, x0, x1, 0.0f, sl, t, drop, -1.0f, 0.0f));
    if (d.cover >= 0) {
        FireRng rng;
        rng.s ^= uint32_t(w * 1000.0f) * 2654435761u ^ uint32_t(sl * 1000.0f) * 40503u ^ 0x9E3779B9u;
        const float side = 0.04f;
        const Clip cl = {x0 - side, 0.0f, x1 + side, 0.0f};
        lay_thatch(d.draw_verts, d.draw_idx, rng, sA, cl, d.cover_course, d.cover_thickness);
        lay_thatch(d.draw_verts, d.draw_idx, rng, sB, cl, d.cover_course, d.cover_thickness);
        lay_rafters(d.draw_verts, d.draw_idx, sA, cl, x0 - side, x1 + side, t);
        lay_rafters(d.draw_verts, d.draw_idx, sB, cl, x0 - side, x1 + side, t);
        // THE RIDGE ROLL: the two slopes' last courses taper onto the plate
        // at the peak and leave a seam there, which a roll of straw laid
        // along it covers -- as on a real thatch.
        const float tc = d.cover_thickness;
        // BEDDED INTO THE STRAW, not sat on it: lifted 0.4 tc on a radius of
        // 0.8 tc it left a shadowed slit under it either side, which from
        // above read as a gap along the ridge.
        const float a[3] = {x0 - side, r + 0.1f * tc, 0.0f};
        const float b[3] = {x1 + side, r + 0.1f * tc, 0.0f};
        add_log(d.draw_verts, d.draw_idx, a, b, 1.0f * tc, 4.0f, 16);
    }
}

// --- A HIP AND A VALLEY ----------------------------------------------------
// A square of roof where two runs turn a corner: two triangular planes, one
// rising up z and one rising up x, meeting on the diagonal. Their tops are
// r min(u, v) for a HIP -- the outside corner, its eaves on the -x and -z
// edges and its apex at +x +z, where the two runs' ridges meet -- and
// r max(u, v) for a VALLEY, the inside corner, low only at -x -z. The +x
// edge of a hip and the -x edge of a valley meet a straight roof run up z,
// and the z edges one turned a quarter round, so the corner continues
// whatever the runs on either side of it are.
void build_corner(PieceDef& d, bool hip) {
    const float L = d.w, t = d.thickness;
    const float r = d.rise > 0.0f ? d.rise : L;
    const float sl = std::sqrt(r * r + L * L);
    const float drop = t * sl / L;
    const float x0 = -0.5f * L, x1 = 0.5f * L, z0 = -0.5f * L, z1 = 0.5f * L;
    const float nV[3] = {0.0f, L / sl, -r / sl};       // the plane rising up z
    const float nU[3] = {-r / sl, L / sl, 0.0f};       // and the one rising up x
    const float dV[3] = {-nV[0], -nV[1], -nV[2]}, dU[3] = {-nU[0], -nU[1], -nU[2]};
    auto top = [&](float x, float z) {
        const float u = (x - x0) / L, v = (z - z0) / L;
        return r * (hip ? (std::min)(u, v) : (std::max)(u, v));
    };
    // The plan corners, and each plane's triangle: right angle first.
    const float P00[2] = {x0, z0}, P10[2] = {x1, z0}, P01[2] = {x0, z1}, P11[2] = {x1, z1};
    const float* triV[3];
    const float* triU[3];
    if (hip) {
        triV[0] = P10; triV[1] = P00; triV[2] = P11;
        triU[0] = P01; triU[1] = P00; triU[2] = P11;
    } else {
        triV[0] = P01; triV[1] = P11; triV[2] = P00;
        triU[0] = P10; triU[1] = P11; triU[2] = P00;
    }
    auto pt3 = [&](const float* p, float dy, float out[3]) {
        out[0] = p[0];
        out[1] = top(p[0], p[1]) + dy;
        out[2] = p[1];
    };
    // The lightmap: each triangle's top and underside, as the parallelogram
    // on its legs.
    for (int pass = 0; pass < 2; ++pass) {
        const float dy = pass ? -drop : 0.0f;
        for (int pl = 0; pl < 2; ++pl) {
            const float* const* tr = pl ? triU : triV;
            float o[3], a[3], b[3];
            pt3(tr[0], dy, o);
            pt3(tr[1], dy, a);
            pt3(tr[2], dy, b);
            const float u[3] = {a[0] - o[0], a[1] - o[1], a[2] - o[2]};
            const float w[3] = {b[0] - o[0], b[1] - o[1], b[2] - o[2]};
            lm_face(d, o, u, w, pass ? (pl ? dU : dV) : (pl ? nU : nV));
        }
    }
    d.lm_triangles = true;
    d.lo[0] = x0; d.lo[1] = -drop; d.lo[2] = z0;
    d.hi[0] = x1; d.hi[1] = r;     d.hi[2] = z1;
    // The plate, closed: the two triangles top and bottom and the square's
    // four edges, each a parallelogram since every edge's top is straight.
    std::vector<PieceDef::Vertex>& cv = d.collide_verts;
    std::vector<uint32_t>& ci = d.collide_idx;
    for (int pass = 0; pass < 2; ++pass) {
        const float dy = pass ? -drop : 0.0f;
        for (int pl = 0; pl < 2; ++pl) {
            const float* const* tr = pl ? triU : triV;
            float a[3], b[3], c[3];
            pt3(tr[0], dy, a);
            pt3(tr[1], dy, b);
            pt3(tr[2], dy, c);
            add_quad_out(cv, ci, a, b, c, c, pass ? (pl ? dU : dV) : (pl ? nU : nV), 0.0f);
        }
    }
    {
        const float* ring[4] = {P00, P10, P11, P01};
        for (int e = 0; e < 4; ++e) {
            const float* p = ring[e];
            const float* q = ring[(e + 1) % 4];
            float a[3], b[3], c[3], f[3];
            pt3(p, 0.0f, a);
            pt3(q, 0.0f, b);
            pt3(q, -drop, c);
            pt3(p, -drop, f);
            const float mx = 0.5f * (p[0] + q[0]), mz = 0.5f * (p[1] + q[1]);
            const float out[3] = {std::fabs(mx) > std::fabs(mz) ? (mx > 0 ? 1.0f : -1.0f) : 0.0f, 0.0f,
                                  std::fabs(mx) > std::fabs(mz) ? 0.0f : (mz > 0 ? 1.0f : -1.0f)};
            add_quad_out(cv, ci, a, b, c, f, out, 0.0f);
        }
    }
    d.draw_verts = cv;
    d.draw_idx = ci;
    // THE TWO SLOPES' FRAMES. The one rising up z has its eave along x at
    // z0, as a straight roof does; the one rising up x has its eave along z
    // at x0.
    const Slope sV = {{0.0f, 0.0f, z0}, {1.0f, 0.0f, 0.0f}, {0.0f, r / sl, L / sl},
                      {nV[0], nV[1], nV[2]}, sl};
    const Slope sU = {{x0, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {L / sl, r / sl, 0.0f},
                      {nU[0], nU[1], nU[2]}, sl};
    // THE DIAGONAL in each frame: s up the slope is (s / sl) of the square,
    // so the other coordinate at the diagonal is x0 + (L / sl) s -- which is
    // a hip's lower bound and a valley's upper one.
    const float k = L / sl;
    const float side = 0.04f;
    // THE LIGHT'S STRIPS: conservative (GiPart says why), four per triangle.
    for (int i = 0; i < kCornerStrips; ++i) {
        const float f0 = float(i) / float(kCornerStrips), f1 = float(i + 1) / float(kCornerStrips);
        const float s0 = f0 * sl, s1 = f1 * sl;
        // On a hip a strip covers from the diagonal at its LOWER edge out to
        // the far side; on a valley from the near side to the diagonal at
        // its UPPER edge.
        const float lo = hip ? x0 + L * f0 : x0, hi = hip ? x1 : x0 + L * f1;
        d.gi_parts.push_back(plate_part(sV, lo, hi, s0, s1, t, drop, 1.0f, 0.0f));
        const float lz = hip ? z0 + L * f0 : z0, hz = hip ? z1 : z0 + L * f1;
        // The part rising up x: its yawed z runs along +x, so its own x runs
        // along -z (cy 0, sy -1).
        d.gi_parts.push_back(plate_part(sU, lz, hz, s0, s1, t, drop, 0.0f, -1.0f));
    }
    if (d.cover >= 0) {
        FireRng rng;
        rng.s ^= uint32_t(L * 1000.0f) * 2654435761u ^ uint32_t(sl * 1000.0f) * 40503u ^
                 (hip ? 0x51ED270Bu : 0x2C1B3C6Du);
        const float tc = d.cover_thickness;
        // A HIP's courses stop AT the diagonal and a roll covers the seam; a
        // VALLEY's run a few centimetres PAST it, where each plane's straw
        // sinks under the other's -- the two sweep together, which is how a
        // valley is thatched.
        const float m = 0.06f;
        const Clip cV = hip ? Clip{x0, k, x1 + side, 0.0f} : Clip{x0 - side, 0.0f, x0 + m, k};
        const Clip cU = hip ? Clip{z0, k, z1 + side, 0.0f} : Clip{z0 - side, 0.0f, z0 + m, k};
        lay_thatch(d.draw_verts, d.draw_idx, rng, sV, cV, d.cover_course, tc);
        lay_thatch(d.draw_verts, d.draw_idx, rng, sU, cU, d.cover_course, tc);
        lay_rafters(d.draw_verts, d.draw_idx, sV, cV, x0 - side, x1 + side, t);
        lay_rafters(d.draw_verts, d.draw_idx, sU, cU, z0 - side, z1 + side, t);
        // THE DIAGONAL'S OWN RAFTER, under the crease.
        {
            const float a[3] = {x0, -drop - 0.04f, z0}, b[3] = {x1, r - drop - 0.04f, z1};
            add_log(d.draw_verts, d.draw_idx, a, b, 0.07f, 5.0f);
        }
        // THE HIP ROLL: a roll of straw down the hip line, from past the
        // eave corner to the apex, lifted along the two planes' bisector.
        if (hip) {
            float bis[3] = {nV[0] + nU[0], nV[1] + nU[1], nV[2] + nU[2]};
            const float bl = std::sqrt(bis[0] * bis[0] + bis[1] * bis[1] + bis[2] * bis[2]);
            // Bedded in, as the ridge cap's roll is.
            for (int kk = 0; kk < 3; ++kk) bis[kk] *= 0.15f * tc / bl;
            const float ve = -0.14f / sl;
            const float a[3] = {x0 + L * ve + bis[0], r * ve + bis[1], z0 + L * ve + bis[2]};
            const float b[3] = {x1 + bis[0], r + bis[1], z1 + bis[2]};
            add_log(d.draw_verts, d.draw_idx, a, b, 1.0f * tc, 4.0f, 16);
        }
    }
}

}  // namespace

// --- THE LIGHTMAP'S TILE (docs/adr-012 phase 0) ------------------------
// One rect per quad of the mesh, shelf-packed into a tile the atlas hands
// out whole. See Face in the header for why a face IS a quad and why the
// mapping is clamped-centre.
void PieceTable::build_lightmap(PieceDef& d) {
    d.faces.clear();
    d.lm_w = d.lm_h = 0;
    d.lm_texels = 0;
    if (d.verts.size() % 4 != 0)
        throw std::runtime_error(d.id + ": the mesh is not quads, so its faces cannot be derived");
    const int nf = int(d.verts.size() / 4);
    if (nf > kMaxFaces)
        throw std::runtime_error(d.id + ": " + std::to_string(nf) + " quads, over kMaxFaces " +
                                 std::to_string(kMaxFaces));
    // Each face's own two extents, in metres, off the quad's ring: u runs
    // v0 -> v1 and v runs v0 -> v3. Both are affine over the quad (every
    // one in this table is a parallelogram, the roof's sheared plate
    // included), so a bilinear uv is exact.
    struct Rect { int n[2]; int w, h; int x, y; };
    std::vector<Rect> r;
    r.resize(size_t(nf));
    for (int fi = 0; fi < nf; ++fi) {
        const PieceDef::Vertex* q = &d.verts[size_t(fi) * 4];
        float e[2] = {0, 0};
        for (int k = 0; k < 3; ++k) {
            const float du = q[1].pos[k] - q[0].pos[k], dv = q[3].pos[k] - q[0].pos[k];
            e[0] += du * du;
            e[1] += dv * dv;
        }
        for (int a = 0; a < 2; ++a) {
            const float len = std::sqrt(e[a]);
            int n = int(std::ceil(len / kLightmapTexel - 1e-4f));
            if (n < 1) n = 1;
            if (n > kMaxFaceTexels)
                throw std::runtime_error(d.id + ": a face is " + std::to_string(len) +
                                         " m, which wants " + std::to_string(n) +
                                         " lightmap texels against kMaxFaceTexels " +
                                         std::to_string(kMaxFaceTexels));
            r[size_t(fi)].n[a] = n;
        }
        // ONE TEXEL OF SEPARATION, shared between neighbours: see Face.
        r[size_t(fi)].w = r[size_t(fi)].n[0] + 1;
        r[size_t(fi)].h = r[size_t(fi)].n[1] + 1;
        d.lm_texels += r[size_t(fi)].n[0] * r[size_t(fi)].n[1];
    }
    // Shelf-packed, tallest first, over every tile width worth trying --
    // six rects and a hundred widths is nothing, and the alternative is a
    // constant aspect that is wrong for a post and for a floor alike.
    std::vector<int> order;
    order.resize(size_t(nf));
    for (int i = 0; i < nf; ++i) order[size_t(i)] = i;
    std::stable_sort(order.begin(), order.end(),
                     [&](int a, int b) { return r[size_t(a)].h > r[size_t(b)].h; });
    int widest = 0, total = 0;
    for (const Rect& q : r) { widest = (std::max)(widest, q.w); total += q.w; }
    int best_w = 0, best_h = 0;
    for (int W = widest; W <= total; ++W) {
        int x = 0, y = 0, rowh = 0, used = 0;
        for (int i : order) {
            if (x + r[size_t(i)].w > W) { x = 0; y += rowh; rowh = 0; }
            x += r[size_t(i)].w;
            used = (std::max)(used, x);
            rowh = (std::max)(rowh, r[size_t(i)].h);
        }
        const int h = y + rowh;
        if (best_w == 0 || used * h < best_w * best_h ||
            (used * h == best_w * best_h && std::abs(used - h) < std::abs(best_w - best_h))) {
            best_w = used;
            best_h = h;
        }
    }
    {
        int x = 0, y = 0, rowh = 0;
        for (int i : order) {
            if (x + r[size_t(i)].w > best_w) { x = 0; y += rowh; rowh = 0; }
            r[size_t(i)].x = x;
            r[size_t(i)].y = y;
            x += r[size_t(i)].w;
            rowh = (std::max)(rowh, r[size_t(i)].h);
        }
    }
    d.lm_w = best_w;
    d.lm_h = best_h;
    d.faces.resize(size_t(nf));
    for (int fi = 0; fi < nf; ++fi) {
        Face& fa = d.faces[size_t(fi)];
        fa.o[0] = float(r[size_t(fi)].x);
        fa.o[1] = float(r[size_t(fi)].y);
        fa.n[0] = r[size_t(fi)].n[0];
        fa.n[1] = r[size_t(fi)].n[1];
        // CLAMPED-CENTRE: u 0 -> the first texel's centre, u 1 -> the
        // last's, so a bilinear fetch stays inside this face whatever the
        // size and a one-texel face is simply constant.
        PieceDef::Vertex* q = &d.verts[size_t(fi) * 4];
        for (int c = 0; c < 4; ++c) {
            const float u = (c == 1 || c == 2) ? 1.0f : 0.0f;
            const float v = (c >= 2) ? 1.0f : 0.0f;
            q[c].lm[0] = fa.o[0] + 0.5f + u * float(fa.n[0] - 1);
            q[c].lm[1] = fa.o[1] + 0.5f + v * float(fa.n[1] - 1);
        }
    }
}

// The whole of a piece's geometry, from its kind and its numbers. Model
// space: x across the width, y up, z across the thickness or the depth,
// and the origin at the middle of the FOOT so a wall stands on y 0 and a
// floor lies at y 0.
void PieceTable::build_geometry(PieceDef& d) {
    const float t = d.thickness;
    switch (d.kind) {
        case PieceKind::Wall: {
            // w across, h up, t thick.
            const float lo[3] = {-0.5f * d.w, 0.0f, -0.5f * t};
            const float hi[3] = {0.5f * d.w, d.h, 0.5f * t};
            add_box(d.verts, d.idx, lo, hi);
            for (int k = 0; k < 3; ++k) { d.lo[k] = lo[k]; d.hi[k] = hi[k]; }
            if (d.brace) build_braces(d);
            break;
        }
        case PieceKind::Floor: {
            // w across, h deep, t thick, lying flat.
            const float lo[3] = {-0.5f * d.w, 0.0f, -0.5f * d.h};
            const float hi[3] = {0.5f * d.w, t, 0.5f * d.h};
            add_box(d.verts, d.idx, lo, hi);
            for (int k = 0; k < 3; ++k) { d.lo[k] = lo[k]; d.hi[k] = hi[k]; }
            break;
        }
        case PieceKind::Roof45:
        case PieceKind::Stair: {
            // A SLOPED PLATE: w across, rising `rise` over h of depth, so
            // 45 degrees when they are equal -- which is what the kind is
            // named for and what every roof in the table was until a
            // shallower one was wanted. Built as a sheared box -- two
            // triangles up the side and a quad top and bottom -- rather
            // than a rotated floor, because the eave has to meet a wall's
            // top edge square.
            const float x0 = -0.5f * d.w, x1 = 0.5f * d.w;
            const float z0 = -0.5f * d.h, z1 = 0.5f * d.h;
            const float rise = d.rise > 0.0f ? d.rise : d.h;
            // Four corners of the sloping plate, low at z0, high at z1.
            const float plate[4][3] = {{x0, 0.0f, z0}, {x1, 0.0f, z0},
                                       {x1, rise, z1}, {x0, rise, z1}};
            // The plate's own length and normal, and the VERTICAL drop
            // that gives it `t` of thickness measured perpendicular. At
            // 45 degrees that drop is t x sqrt(2), which is what it used
            // to be written as -- a constant that was only ever right for
            // one pitch.
            const float slen = std::sqrt(rise * rise + d.h * d.h);
            const float ny = d.h / slen, nz = -rise / slen;
            const float drop = t * slen / d.h;
            auto quad = [&](const float a[3], const float b[3], const float c[3], const float e[3],
                            float nx, float ny, float nz) {
                const uint32_t base = uint32_t(d.verts.size());
                const float* q[4] = {a, b, c, e};
                for (int i = 0; i < 4; ++i) {
                    PieceDef::Vertex x = {};
                    for (int k = 0; k < 3; ++k) x.pos[k] = q[i][k];
                    x.nrm[0] = nx; x.nrm[1] = ny; x.nrm[2] = nz;
                    d.verts.push_back(x);
                }
                d.idx.push_back(base); d.idx.push_back(base + 1); d.idx.push_back(base + 2);
                d.idx.push_back(base); d.idx.push_back(base + 2); d.idx.push_back(base + 3);
            };
            float under[4][3];
            for (int i = 0; i < 4; ++i) {
                under[i][0] = plate[i][0];
                under[i][1] = plate[i][1] - drop;
                under[i][2] = plate[i][2];
            }
            quad(plate[0], plate[1], plate[2], plate[3], 0.0f, ny, nz);
            quad(under[3], under[2], under[1], under[0], 0.0f, -ny, -nz);
            quad(under[0], under[1], plate[1], plate[0], 0.0f, 0.0f, -1.0f);
            quad(plate[3], plate[2], under[2], under[3], 0.0f, 0.0f, 1.0f);
            quad(under[3], under[0], plate[0], plate[3], -1.0f, 0.0f, 0.0f);
            quad(under[1], under[2], plate[2], plate[1], 1.0f, 0.0f, 0.0f);
            d.lo[0] = x0; d.lo[1] = -drop; d.lo[2] = z0;
            d.hi[0] = x1; d.hi[1] = rise;  d.hi[2] = z1;
            // A STAIR puts its steps on the plate and is collided as them;
            // a COVERED roof draws its thatch and rafters over it.
            if (d.kind == PieceKind::Stair) build_stair(d);
            else if (d.cover >= 0) build_thatch(d);
            break;
        }
        // A POST STANDS AND A BEAM LIES, and that is the whole
        // difference between them. Both used to read their numbers
        // differently from every other kind -- a post was square from
        // `thickness` and ignored its row's `w`, a beam was `t` tall and
        // ignored its `h` -- so the data said one thing and the mesh was
        // another. Both are w across, h up, thickness deep now, which is
        // the wall's own reading.
        case PieceKind::Post: {
            const float lo[3] = {-0.5f * d.w, 0.0f, -0.5f * t};
            const float hi[3] = {0.5f * d.w, d.h, 0.5f * t};
            add_box(d.verts, d.idx, lo, hi);
            for (int k = 0; k < 3; ++k) { d.lo[k] = lo[k]; d.hi[k] = hi[k]; }
            break;
        }
        case PieceKind::Beam: {
            const float lo[3] = {-0.5f * d.w, 0.0f, -0.5f * t};
            const float hi[3] = {0.5f * d.w, d.h, 0.5f * t};
            add_box(d.verts, d.idx, lo, hi);
            for (int k = 0; k < 3; ++k) { d.lo[k] = lo[k]; d.hi[k] = hi[k]; }
            break;
        }
        // A FIRE'S BOX is its footprint, w across, h up, thickness deep,
        // and everything the layer derives is derived from that; what is
        // drawn is the fire inside it (build_campfire).
        case PieceKind::Campfire: {
            const float lo[3] = {-0.5f * d.w, 0.0f, -0.5f * t};
            const float hi[3] = {0.5f * d.w, d.h, 0.5f * t};
            add_box(d.verts, d.idx, lo, hi);
            for (int k = 0; k < 3; ++k) { d.lo[k] = lo[k]; d.hi[k] = hi[k]; }
            build_campfire(d);
            break;
        }
        // A SPIT over a fire (ADR-017 decision 6): its box is what the
        // layer derives everything from, and what is drawn is two forked
        // posts, a bar and the meat on it (build_spit).
        case PieceKind::Spit: {
            const float lo[3] = {-0.5f * d.w, 0.0f, -0.5f * t};
            const float hi[3] = {0.5f * d.w, d.h, 0.5f * t};
            add_box(d.verts, d.idx, lo, hi);
            for (int k = 0; k < 3; ++k) { d.lo[k] = lo[k]; d.hi[k] = hi[k]; }
            build_spit(d);
            break;
        }
        // A TANNING RACK: the same box-and-drawn-detail arrangement.
        case PieceKind::Rack: {
            const float lo[3] = {-0.5f * d.w, 0.0f, -0.5f * t};
            const float hi[3] = {0.5f * d.w, d.h, 0.5f * t};
            add_box(d.verts, d.idx, lo, hi);
            for (int k = 0; k < 3; ++k) { d.lo[k] = lo[k]; d.hi[k] = hi[k]; }
            build_rack(d);
            break;
        }
        // A RAFT (ADR-023): the box is the whole of it, mast and rudder
        // included -- the draw culls on it -- and what is drawn is logs,
        // rope and a leather sail (build_raft).
        case PieceKind::Raft: {
            const float r = 0.5f * t;
            float lo[3] = {-0.5f * d.w - 0.1f, -0.62f, -0.5f * d.h - 0.62f};
            float hi[3] = {0.5f * d.w + 0.1f, 2.6f, 0.5f * d.h + 0.15f};
            // A RIG's own frame is the mast's foot.
            if (d.vessel_part == PieceDef::VesselPart::Rig) {
                lo[0] = -1.0f; lo[1] = 0.0f; lo[2] = -1.0f;
                hi[0] = 1.0f; hi[1] = 2.6f; hi[2] = 1.0f;
            }
            // ITS SIX FACES ARE A TOKEN: a raft is never placed, so the
            // surface cache never gives it a tile -- it draws with the
            // open-ground answer -- and a box the size of the raft would ask
            // the loader's tile check for 3,664 texels it will never get. The
            // cull extent (lo, hi) is the whole raft.
            const float tlo[3] = {-0.25f, -r, -0.25f}, thi[3] = {0.25f, r, 0.25f};
            add_box(d.verts, d.idx, tlo, thi);
            for (int k = 0; k < 3; ++k) { d.lo[k] = lo[k]; d.hi[k] = hi[k]; }
            build_raft(d);
            break;
        }
        // THE PIECES THAT ARE NOT BOXES (GiPart in the header): their
        // `verts` are the lightmap's parallelograms only, and what they
        // draw, collide as and show the light are made beside them.
        case PieceKind::Gable: build_gable(d); break;
        case PieceKind::RoofCap: build_cap(d); break;
        case PieceKind::RoofHip: build_corner(d, true); break;
        case PieceKind::RoofValley: build_corner(d, false); break;
    }
    // THE COLLISION HULL IS THE DRAWN MESH, wound the other way: the
    // draw's triangles are clockwise from outside for D3D and Jolt reads
    // those as back faces, whose rays it ignores -- the trap the rocks'
    // physics copy already records.
    //
    // It was the piece's axis-aligned BOX, on the grounds that a merged
    // cell wants as few triangles as it can get and nothing is gained by
    // colliding a roof's bevel exactly. The first half is true and the
    // second was wrong about which piece: every other kind IS a box, so
    // the box cost nothing and bought nothing, and a ROOF is a sheared
    // plate whose box is the whole 2 x 2 x 2 m of air it leans over. A
    // roofed room could not be walked into, and a player reported exactly
    // that, guessing the cause exactly. The mesh is six quads for every
    // kind in the table, roof included, so this is the same twelve
    // triangles and the right shape.
    {
        // ...or what the kind says it collides as, where that is neither
        // the box nor what is drawn: a STAIR is its plate plus a box per
        // step (build_stair says why).
        const std::vector<PieceDef::Vertex>& cv =
            d.collide_verts.empty() ? d.verts : d.collide_verts;
        const std::vector<uint32_t>& ci = d.collide_verts.empty() ? d.idx : d.collide_idx;
        d.hull.reserve(cv.size() * 3);
        for (const PieceDef::Vertex& x : cv)
            for (int k = 0; k < 3; ++k) d.hull.push_back(x.pos[k]);
        d.hull_idx.reserve(ci.size());
        for (size_t i = 0; i + 2 < ci.size(); i += 3) {
            d.hull_idx.push_back(ci[i]);
            d.hull_idx.push_back(ci[i + 2]);
            d.hull_idx.push_back(ci[i + 1]);
        }
    }
    // The bounding sphere about the origin, for the snap search.
    for (int c = 0; c < 8; ++c) {
        const float l[3] = {(c & 1) ? d.hi[0] : d.lo[0], (c & 2) ? d.hi[1] : d.lo[1],
                            (c & 4) ? d.hi[2] : d.lo[2]};
        const float r = std::sqrt(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]);
        if (r > d.radius) d.radius = r;
    }
    // THE SHAPE THE LIGHT SEES, from the same numbers (ADR-010 decision
    // 11; the argument is on PieceDef). Every kind but a roof is its own
    // box; a roof is its PLATE, pitched, because its box is the wedge.
    for (int k = 0; k < 3; ++k) {
        d.gi_c[k] = 0.5f * (d.lo[k] + d.hi[k]);
        d.gi_h[k] = 0.5f * (d.hi[k] - d.lo[k]);
    }
    d.gi_cp = 1.0f;
    d.gi_sp = 0.0f;
    // A RAFT IS NEVER IN THE GI (it is never placed): its shape there is
    // the token box its six faces are, so nothing derived from it lies.
    if (d.kind == PieceKind::Raft) {
        d.gi_c[0] = d.gi_c[1] = d.gi_c[2] = 0.0f;
        d.gi_h[0] = 0.25f; d.gi_h[1] = 0.5f * d.thickness; d.gi_h[2] = 0.25f;
    }
    if (d.kind == PieceKind::Roof45 || d.kind == PieceKind::Stair) {
        const float t = d.thickness;
        const float rise = d.rise > 0.0f ? d.rise : d.h;
        const float slen = std::sqrt(rise * rise + d.h * d.h);
        const float drop = t * slen / d.h;          // the mesh's own vertical drop
        d.gi_c[0] = 0.0f;
        d.gi_c[1] = 0.5f * (rise - drop);           // the mid-surface's middle
        d.gi_c[2] = 0.0f;
        d.gi_h[0] = 0.5f * d.w;
        d.gi_h[1] = 0.5f * t;                       // thickness PERPENDICULAR, not vertical
        d.gi_h[2] = 0.5f * slen;                    // the slope's own length
        d.gi_cp = d.h / slen;
        d.gi_sp = rise / slen;
    }
    // DOES THE LIGHT TRACE IT (ADR-011 phase 0)? The widest shadow the
    // piece can cast is the largest of its GI box's three faces, and the
    // rule is that against the fine cascade's pitch: see PieceDef. A row
    // that said so itself is left alone -- `occludes_set`.
    {
        const float f01 = 4.0f * d.gi_h[0] * d.gi_h[1];
        const float f12 = 4.0f * d.gi_h[1] * d.gi_h[2];
        const float f02 = 4.0f * d.gi_h[0] * d.gi_h[2];
        d.gi_section = (std::max)(f01, (std::max)(f12, f02));
        if (!d.occludes_set) d.occludes = d.gi_section >= kGiOccludeArea;
    }
    // THE LIGHTMAP'S TILE, from the quads the mesh has just emitted.
    build_lightmap(d);
    // ...and a DETAILED mesh reads it through the box: each vertex takes the
    // face whose normal it is nearest, projected onto that face's own uv.
    // Every texel a fire is lit by is one the box was traced for.
    for (PieceDef::Vertex& x : d.draw_verts) {
        // A BRACE TAKES THE FACE IT IS LAID ON, not the one each of its own
        // quads happens to face. A rail's top and bottom are 4 cm strips of
        // the room's own light, and by their normals they would take the
        // wall's 12 cm TOP and BOTTOM rims -- which are the squeezed gaps
        // under the floor above and against the deck below, and nothing
        // like what a rail in a room is lit by.
        // A STAIR'S TREADS AND RISERS take the PLATE's top face, which is
        // the first quad every pitched piece emits: by their own normals a
        // riser would take the plate's thin lower end cap, so every riser
        // on the flight would be lit by the one strip of wood at its foot.
        const float laid[3] = {0.0f, 0.0f, -1.0f};
        const float front[3] = {0.0f, 0.0f, 1.0f};
        const float* nd = x.nrm;
        if (x.mat < -1.5f && x.mat > -2.5f) nd = d.verts[0].nrm;
        else if (x.mat < -0.5f && x.mat > -1.5f) nd = laid;
        // A GABLE'S BEAM takes the gable's sloping top where it faces up the
        // way that does, and the broad faces otherwise: by its own normal its
        // underside would take the 12 cm FOOT, which sits on a wall top.
        // Its UNDERSIDE straddles the wall -- half of it is outside -- so it
        // takes the face on its own side: the front where it is in front.
        else if (x.mat < -3.5f && x.mat > -4.5f && d.verts.size() >= 20) {
            const float* ts = d.verts[16].nrm;
            const float up = x.nrm[0] * ts[0] + x.nrm[1] * ts[1] + x.nrm[2] * ts[2];
            if (up < 0.5f && std::fabs(x.nrm[2]) < 0.5f) nd = x.pos[2] >= 0.0f ? front : laid;
        }
        // A RAFTER IS UNDER THE PLATE, all of it. By its own normals its top
        // half took the plate's TOP face -- the outside, in daylight -- and
        // in a sealed room every rafter was a bright line in the dark. It
        // takes the underside its own side faces.
        //
        // ...AND NOT A RIM. Bent down from its own normal, a rafter's SIDE
        // (normal +-x) asked for (+-1, -1, 0), which a plate's +-x rim meets
        // at 1.0 and its pitched underside at 0.71 -- so the sides of every
        // rafter read the plate's outer edge strip, which sees the sky, and
        // inside a dark room each rafter was a pale line lit as daylight
        // (the plate's own boards beside it dark, as they should be). So it
        // takes THE UNDERSIDE IT LIES AGAINST: of the faces pointing down,
        // the one most square to its own axis -- which on a hip or a valley,
        // with two planes, is the plane the rafter actually runs up.
        float rafter[3];
        if (x.mat > 4.5f && x.mat < 5.5f) {
            rafter[0] = x.nrm[0];
            rafter[1] = -std::fabs(x.nrm[1]) - 1.0f;
            rafter[2] = x.nrm[2];
            nd = rafter;
            const float tl = x.tan[0] * x.tan[0] + x.tan[1] * x.tan[1] + x.tan[2] * x.tan[2];
            int under = -1;
            float sq = 2.0f;
            for (size_t f = 0; tl > 0.25f && f < d.faces.size(); ++f) {
                const float* m = d.verts[f * 4].nrm;
                if (m[1] > -0.2f) continue;
                const float s = std::fabs(m[0] * x.tan[0] + m[1] * x.tan[1] + m[2] * x.tan[2]);
                if (s < sq - 1e-4f) { sq = s; under = int(f); }
            }
            if (under >= 0) nd = d.verts[size_t(under) * 4].nrm;
        }
        // AND THATCH IS ON TOP OF IT, all of it -- a bundle's butt facing
        // down the slope, the fringe, and a ridge roll's underside, which by
        // its own normal took a plate's UNDERSIDE and drew a black band along
        // every ridge. It takes the top face its own side faces.
        float straw[3];
        if (x.mat > 3.5f && x.mat < 4.5f || x.mat > 5.5f) {
            straw[0] = x.nrm[0];
            straw[1] = std::fabs(x.nrm[1]) + 1.0f;
            straw[2] = x.nrm[2];
            nd = straw;
        }
        int best = 0;
        float bd = -2.0f;
        for (size_t f = 0; f < d.faces.size(); ++f) {
            const float* m = d.verts[f * 4].nrm;
            const float dp = m[0] * nd[0] + m[1] * nd[1] + m[2] * nd[2];
            if (dp > bd) { bd = dp; best = int(f); }
        }
        const PieceDef::Vertex* q = &d.verts[size_t(best) * 4];
        float du[3], dv[3], dp[3];
        float uu = 0.0f, vv = 0.0f, pu = 0.0f, pv = 0.0f;
        for (int k = 0; k < 3; ++k) {
            du[k] = q[1].pos[k] - q[0].pos[k];
            dv[k] = q[3].pos[k] - q[0].pos[k];
            dp[k] = x.pos[k] - q[0].pos[k];
            uu += du[k] * du[k]; vv += dv[k] * dv[k];
            pu += dp[k] * du[k]; pv += dp[k] * dv[k];
        }
        float u = (std::min)(1.0f, (std::max)(0.0f, uu > 0.0f ? pu / uu : 0.0f));
        float w = (std::min)(1.0f, (std::max)(0.0f, vv > 0.0f ? pv / vv : 0.0f));
        const Face& fa = d.faces[size_t(best)];
        // PAST A TRIANGLE'S DIAGONAL IS OPEN AIR. A rafter ending at a hip
        // line has its end a few centimetres over it, and read the texels
        // there -- which see the sky -- as a bright band across every one.
        // Pulled back along the diagonal's normal, a texel and a half inside
        // so the smooth bilinear fetch takes nothing from past it either.
        if (d.lm_triangles) {
            const float span = float((std::min)(fa.n[0], fa.n[1]) - 1);
            const float lim = span > 3.0f ? 1.0f - 1.5f / span : 0.5f;
            if (u + w > lim) {
                const float e = 0.5f * (u + w - lim);
                u = (std::max)(0.0f, u - e);
                w = (std::max)(0.0f, w - e);
            }
        }
        x.lm[0] = fa.o[0] + 0.5f + u * float(fa.n[0] - 1);
        x.lm[1] = fa.o[1] + 0.5f + w * float(fa.n[1] - 1);
    }
    // THE SNAP SKELETON, from the box the mesh has just set. One lattice
    // for every kind: see SnapPoint in the header for why a point is all
    // a socket is now.
    build_snaps(d);
}

bool PieceTable::load(const char* path, std::string& error) {
    p_.clear();
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        // THE MATERIALS FIRST, because a piece names one. The table is
        // never empty: with no block at all there is one wood, so an old
        // pieces.json loads and every row means what it always meant.
        m_.clear();
        if (root.has("materials")) {
            const jsonlite::Array& ml = root.array("materials");
            for (size_t i = 0; i < ml.size(); ++i) {
                const jsonlite::Value& e = ml[i];
                MaterialDef m;
                m.id = e.string("id");
                if (m.id.empty()) throw std::runtime_error("a material with no id");
                if (find_material(m.id) >= 0)
                    throw std::runtime_error("two materials called " + m.id);
                if (e.has("albedo")) {
                    float c[3] = {0.0f, 0.0f, 0.0f};
                    parse_colour(e.string("albedo"), c);
                    // Authored sRGB and linearised once, here: an albedo
                    // multiplies a radiance, so it is linear by the time
                    // anything downstream sees it.
                    for (int k = 0; k < 3; ++k) { m.albedo[k] = srgb_to_linear(c[k]); m.albedo_srgb[k] = c[k]; }
                }
                for (int k = 0; k < 3; ++k)
                    if (m.albedo[k] < 0.0f || m.albedo[k] > 1.0f)
                        throw std::runtime_error(m.id + ": albedo is a reflectance, 0 to 1");
                if (e.has("occludes_light")) m.occludes_light = e.boolean("occludes_light");
                if (e.has("scans")) {
                    const jsonlite::Value& sc = e.at("scans");
                    if (sc.has("boards")) m.scan_boards = sc.string("boards");
                    if (sc.has("shingles")) m.scan_shingles = sc.string("shingles");
                    if (sc.has("timber")) m.scan_timber = sc.string("timber");
                    if (sc.has("cover")) m.scan_cover = sc.string("cover");
                }
                m_.push_back(m);
            }
        }
        if (m_.empty()) m_.push_back(MaterialDef{"wood", {0.12f, 0.06f, 0.025f}, true});

        const jsonlite::Array& list = root.array("pieces");
        for (size_t i = 0; i < list.size(); ++i) {
            const jsonlite::Value& e = list[i];
            PieceDef d;
            d.id = e.string("id");
            d.name = e.has("name") ? e.string("name") : d.id;
            if (e.has("category")) d.category = e.string("category");
            if (e.has("health")) d.health = float(e.number("health"));
            if (e.has("colour")) parse_colour(e.string("colour"), d.colour);
            // WHAT IT IS MADE OF. Named, and REFUSED if the name is not in
            // the table -- a typo that silently fell back to wood would
            // put a stone wall's bounce, its window bit and one day its
            // structural rule on the wrong axis, and all three are
            // invisible in a still.
            if (e.has("material")) {
                const std::string mid = e.string("material");
                d.material = find_material(mid);
                if (d.material < 0) throw std::runtime_error(d.id + ": no material called " + mid);
            }
            // The material's bit unless the row overrides it below.
            d.occludes_light = m_[size_t(d.material)].occludes_light;
            const jsonlite::Value& sh = e.at("shape");
            const std::string kind = sh.string("kind");
            if (kind == "wall") d.kind = PieceKind::Wall;
            else if (kind == "floor") d.kind = PieceKind::Floor;
            else if (kind == "roof_45") d.kind = PieceKind::Roof45;
            else if (kind == "post") d.kind = PieceKind::Post;
            else if (kind == "beam") d.kind = PieceKind::Beam;
            else if (kind == "campfire") d.kind = PieceKind::Campfire;
            else if (kind == "stair") d.kind = PieceKind::Stair;
            else if (kind == "gable") d.kind = PieceKind::Gable;
            else if (kind == "roof_cap") d.kind = PieceKind::RoofCap;
            else if (kind == "roof_ocorner") d.kind = PieceKind::RoofHip;
            else if (kind == "roof_icorner") d.kind = PieceKind::RoofValley;
            else if (kind == "spit") d.kind = PieceKind::Spit;
            else if (kind == "rack") d.kind = PieceKind::Rack;
            else if (kind == "raft") d.kind = PieceKind::Raft;
            else throw std::runtime_error(d.id + ": shape.kind is wall, floor, roof_45, post, beam, "
                                                 "campfire, stair, gable, roof_cap, roof_ocorner, "
                                                 "roof_icorner, spit, rack or raft");
            if (sh.has("w")) d.w = float(sh.number("w"));
            if (sh.has("h")) d.h = float(sh.number("h"));
            if (sh.has("rise")) d.rise = float(sh.number("rise"));
            if (sh.has("thickness")) d.thickness = float(sh.number("thickness"));
            if (sh.has("opening")) {
                const jsonlite::Value& op = sh.at("opening");
                d.opening[0] = float(op.number("w"));
                d.opening[1] = float(op.number("h"));
                if (d.opening[0] <= 0.0f || d.opening[1] <= 0.0f)
                    throw std::runtime_error(d.id + ": shape.opening w and h must be positive");
                if (d.kind != PieceKind::Wall)
                    throw std::runtime_error(d.id + ": only a wall has an opening");
            }
            if (d.rise < 0.0f) throw std::runtime_error(d.id + ": shape.rise must be positive");
            // A ROOF OF ANY SHAPE IS A PLATE WITH A PITCH: the plain one, its
            // cap and its two corners. A GABLE's pitch is its own h over w,
            // so a rise on one would be a second number for the same thing.
            const bool roofish = d.kind == PieceKind::Roof45 || d.kind == PieceKind::RoofCap ||
                                 d.kind == PieceKind::RoofHip || d.kind == PieceKind::RoofValley;
            if (d.rise > 0.0f && !roofish && d.kind != PieceKind::Stair)
                throw std::runtime_error(d.id + ": only a roof or a stair has a rise");
            // A CORNER IS SQUARE: its two planes rise over the same run, so
            // they share a pitch and meet on the 45 degree diagonal the
            // runs either side of it assume.
            if ((d.kind == PieceKind::RoofHip || d.kind == PieceKind::RoofValley) &&
                std::fabs(d.w - d.h) > 1e-4f)
                throw std::runtime_error(d.id + ": a roof corner is square -- w and h must agree");
            // A STAIR'S STEPS, derived: the climb over the riser height the
            // row asks for, rounded. REFUSED and not clamped past the cap,
            // and refused if the draw's packed word could not say what
            // shape it is (build_renderer.cpp packs the run and the climb
            // where a wall's opening goes, in centimetres).
            if (sh.has("step_rise")) {
                if (d.kind != PieceKind::Stair)
                    throw std::runtime_error(d.id + ": only a stair has a step_rise");
                d.step_rise = float(sh.number("step_rise"));
            }
            if (d.kind == PieceKind::Stair) {
                const float climb = d.rise > 0.0f ? d.rise : d.h;
                if (d.step_rise < 0.05f || d.step_rise > 0.6f)
                    throw std::runtime_error(d.id + ": shape.step_rise is 0.05 to 0.6 m");
                d.steps = int(std::floor(climb / d.step_rise + 0.5f));
                if (d.steps < 1) d.steps = 1;
                if (d.steps > kMaxSteps)
                    throw std::runtime_error(d.id + ": more steps than a stair may have");
                if (climb >= 5.11f || d.h >= 5.11f)
                    throw std::runtime_error(d.id + ": a stair's run and climb are capped at 5.1 m, "
                                                    "which is what the draw's packed word holds");
            }
            if (d.w <= 0.0f || d.h <= 0.0f || d.thickness <= 0.0f)
                throw std::runtime_error(d.id + ": shape w, h and thickness must be positive");
            // A GABLE'S RUN AND RISE ride in the draw's packed word as its
            // pitch, in centimetres, as a stair's do (build_renderer.cpp).
            if (d.kind == PieceKind::Gable && (d.w >= 5.11f || d.h >= 5.11f))
                throw std::runtime_error(d.id + ": a gable's run and rise are capped at 5.1 m, "
                                                "which is what the draw's packed word holds");
            if (d.health <= 0.0f) throw std::runtime_error(d.id + ": health must be positive");
            // A HOLE HAS TO LEAVE A FRAME. Checked after w and h are read,
            // and in CENTIMETRES, which is what the draw gets: the opening
            // rides in the instance's `look` word at 1 cm and a frame
            // thinner than that would round away to nothing.
            if (d.has_opening()) {
                if (d.opening[0] > d.w - 0.02f || d.opening[1] > d.h - 0.02f)
                    throw std::runtime_error(d.id + ": shape.opening must leave a frame of at "
                                                    "least 1 cm on every side");
                if (d.opening[0] >= 5.11f || d.opening[1] >= 5.11f)
                    throw std::runtime_error(d.id + ": shape.opening is capped at 5.1 m, which is "
                                                    "what the draw's packed word holds");
                // AND WHERE UP THE WALL IT IS has to survive that word too.
                // The hole is centred on the face, so its middle is half
                // the wall's height, and the draw is told that in QUARTER
                // METRES -- three bits, which is all `look` has left. Every
                // piece in the table is a whole or half metre tall, so the
                // constraint costs nothing today and is refused rather than
                // rounded if it ever would.
                const float cy = 0.5f * d.h;
                const float q = cy / 0.25f;
                if (cy > 1.75f + 1e-4f || std::fabs(q - std::floor(q + 0.5f)) > 1e-3f)
                    throw std::runtime_error(d.id + ": a wall with an opening must be a whole or "
                                                    "half metre tall and at most 3.5 m -- its "
                                                    "middle rides in the draw's packed word in "
                                                    "quarter metres");
            }
            if (e.has("emissive")) {
                const jsonlite::Value& em = e.at("emissive");
                float c[3] = {1.0f, 1.0f, 1.0f};
                if (em.has("colour")) parse_colour(em.string("colour"), c);
                const float nits = em.has("nits") ? float(em.number("nits")) : 0.0f;
                if (nits < 0.0f) throw std::runtime_error(d.id + ": emissive.nits must be positive");
                // Linear nits, which is what both consumers want: the
                // probe rays return a radiance and the draw adds one.
                for (int k = 0; k < 3; ++k) d.emissive[k] = srgb_to_linear(c[k]) * nits;
            }
            if (e.has("bed")) d.bed = e.boolean("bed");
            // WHAT KEEPS IT BURNING: an item a day, until it runs out.
            if (e.has("fuel")) {
                const jsonlite::Value& fu = e.at("fuel");
                d.fuel_item = fu.string("item");
                d.fuel_start = fu.has("start") ? int(fu.number("start")) : 0;
                d.fuel_max = int(fu.number("max"));
                if (fu.has("per_day")) d.fuel_per_day = float(fu.number("per_day"));
                if (d.fuel_max < 1 || d.fuel_start < 0 || d.fuel_start > d.fuel_max || d.fuel_per_day <= 0.0f)
                    throw std::runtime_error(d.id + ": fuel wants 1 <= max, 0 <= start <= max and per_day > 0");
                if (!e.has("light")) throw std::runtime_error(d.id + ": fuel on a piece with no light");
            }
            // WHAT IT COOKS (ADR-017 decision 6).
            if (e.has("cook")) {
                const jsonlite::Value& co = e.at("cook");
                d.cook_slots = int(co.number("slots"));
                if (co.has("fire_m")) d.cook_fire_m = float(co.number("fire_m"));
                for (const jsonlite::Value& r : co.array("foods")) {
                    PieceDef::CookRule cr;
                    cr.raw = r.string("raw");
                    cr.cooked = r.string("cooked");
                    if (r.has("burnt")) cr.burnt = r.string("burnt");
                    if (r.has("cook_s")) cr.cook_s = float(r.number("cook_s"));
                    if (r.has("burn_s")) cr.burn_s = float(r.number("burn_s"));
                    if (cr.raw.empty() || cr.cooked.empty() || cr.cook_s <= 0.0f || cr.burn_s <= 0.0f)
                        throw std::runtime_error(d.id + ": a cook food names raw and cooked, cook_s and burn_s > 0");
                    if (d.cook_rule(cr.raw) >= 0) throw std::runtime_error(d.id + ": cooks " + cr.raw + " twice");
                    d.cook.push_back(cr);
                }
                // Four: the slots' states ride in two floats of the draw's
                // instance, two bytes each (build_renderer.cpp).
                if (d.cook_slots < 1 || d.cook_slots > 4 || d.cook.empty() || d.cook_fire_m <= 0.0f)
                    throw std::runtime_error(d.id + ": cook wants 1 to 4 slots, a food and fire_m > 0");
                if (d.kind != PieceKind::Spit)
                    throw std::runtime_error(d.id + ": only a spit draws what it cooks");
            }
            // WHAT IT BURNS: a local light of its own, placed with it.
            if (e.has("light")) {
                const jsonlite::Value& li = e.at("light");
                d.light_lumens = li.has("lumens") ? float(li.number("lumens")) : 0.0f;
                d.light_range = li.has("range") ? float(li.number("range")) : 0.0f;
                d.light_height = li.has("height") ? float(li.number("height")) : 0.0f;
                if (li.has("flicker")) d.light_flicker = float(li.number("flicker"));
                if (li.has("shadow")) d.light_shadow = li.boolean("shadow");
                if (li.has("bounce")) d.light_bounce = li.boolean("bounce");
                if (li.has("colour")) {
                    float c[3] = {1.0f, 1.0f, 1.0f};
                    parse_colour(li.string("colour"), c);
                    for (int k = 0; k < 3; ++k) c[k] = srgb_to_linear(c[k]);
                    // THE COLOUR, NOT THE POWER: the engine's lights carry a
                    // hue of luminance 1 and their lumens separately, so a
                    // warmer flame is not a dimmer one.
                    const float y = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
                    for (int k = 0; k < 3; ++k) d.light_colour[k] = y > 1e-6f ? c[k] / y : 1.0f;
                }
                if (d.light_lumens < 0.0f || d.light_range < 0.0f)
                    throw std::runtime_error(d.id + ": light.lumens and light.range must be positive");
                if (d.light_lumens > 0.0f && d.light_range <= 0.0f)
                    throw std::runtime_error(d.id + ": a light with lumens needs a range");
            }
            // HOW IT IS PLACED: on the 1 m build lattice like every
            // structural piece, or on a SURFACE -- where you point, on
            // top of whatever is there, snapping to nothing. The second
            // is for the things that merely stand on something.
            if (e.has("placement")) {
                const std::string pm = e.string("placement");
                if (pm == "surface") d.place = PieceDef::PlaceMode::Surface;
                else if (pm == "lattice") d.place = PieceDef::PlaceMode::Lattice;
                else if (pm == "water") d.place = PieceDef::PlaceMode::Water;
                else throw std::runtime_error(d.id + ": placement is lattice, surface or water");
            }
            // A RAFT (ADR-023) floats: it is placed on water and only there,
            // and nothing else is.
            if ((d.kind == PieceKind::Raft) != (d.place == PieceDef::PlaceMode::Water))
                throw std::runtime_error(d.id + ": a raft is placed on water, and only a raft is");
            if (e.has("vessel")) {
                if (d.kind != PieceKind::Raft) throw std::runtime_error(d.id + ": only a raft has a vessel block");
                const jsonlite::Value& vs = e.at("vessel");
                VesselDef& V = d.vessel;
                struct Key { const char* k; float* f; };
                const Key keys[] = {
                    {"mass_kg", &V.mass_kg}, {"draft_m", &V.draft_m}, {"sail_force", &V.sail_force},
                    {"brace_deg", &V.brace_deg}, {"lift_max", &V.lift_max}, {"stall_deg", &V.stall_deg},
                    {"drag_min", &V.drag_min}, {"drag_flat", &V.drag_flat}, {"brace_tau", &V.brace_tau},
                    {"fill_wind", &V.fill_wind}, {"windage", &V.windage},
                    {"drag_fwd", &V.drag_fwd}, {"drag_side", &V.drag_side}, {"drag_lin", &V.drag_lin},
                    {"paddle_n", &V.paddle_n}, {"paddle_back_n", &V.paddle_back_n},
                    {"max_speed", &V.max_speed}, {"turn_still", &V.turn_still},
                    {"turn_per_ms", &V.turn_per_ms}, {"turn_max", &V.turn_max}, {"turn_tau", &V.turn_tau},
                    {"heave_hz", &V.heave_hz}, {"tilt_hz", &V.tilt_hz}, {"max_tilt_deg", &V.max_tilt_deg},
                    {"ram_safe_ms", &V.ram_safe_ms}, {"ram_damage", &V.ram_damage},
                    {"ram_cooldown_s", &V.ram_cooldown_s}, {"sink_s", &V.sink_s},
                    {"min_depth_m", &V.min_depth_m}, {"leave_m", &V.leave_m}, {"board_m", &V.board_m},
                    {"push_n", &V.push_n}, {"push_speed", &V.push_speed}, {"moored_tau_s", &V.moored_tau_s},
                    {"ground_friction", &V.ground_friction}, {"hull_fr", &V.hull_fr}, {"wave_drag", &V.wave_drag}};
                // A TYPO IS REFUSED, never ignored: a speed that silently kept
                // its default is a tuning session spent on nothing.
                for (const auto& kv : vs.obj) {
                    if (kv.first == "_note") continue;
                    bool known = kv.first == "seat" || kv.first == "sail_levels";
                    for (const Key& k : keys)
                        if (kv.first == k.k) { known = true; *k.f = float(vs.number(k.k)); }
                    if (!known) throw std::runtime_error(d.id + ": vessel has no key '" + kv.first + "'");
                }
                if (vs.has("seat")) {
                    const jsonlite::Array& a = vs.array("seat");
                    if (a.size() != 3) throw std::runtime_error(d.id + ": vessel.seat is [x, y, z]");
                    for (int k = 0; k < 3; ++k) V.seat[k] = float(a[size_t(k)].num);
                }
                if (vs.has("sail_levels")) {
                    const jsonlite::Array& a = vs.array("sail_levels");
                    if (a.size() != 4) throw std::runtime_error(d.id + ": vessel.sail_levels is four shares");
                    for (int k = 0; k < 4; ++k) V.sail_levels[k] = float(a[size_t(k)].num);
                }
                if (V.sail_levels[0] != 0.0f)
                    throw std::runtime_error(d.id + ": vessel.sail_levels[0] is the stowed sail and must be 0");
                for (int k = 1; k < 4; ++k)
                    if (!(V.sail_levels[k] > V.sail_levels[k - 1]) || V.sail_levels[k] > 1.0f)
                        throw std::runtime_error(d.id + ": vessel.sail_levels rise from 0 to at most 1");
                if (V.mass_kg <= 0.0f || V.draft_m <= 0.0f || V.max_speed <= 0.0f || V.turn_tau <= 0.0f ||
                    V.heave_hz <= 0.0f || V.tilt_hz <= 0.0f || V.sink_s <= 0.0f || V.max_tilt_deg <= 0.0f ||
                    V.max_tilt_deg >= 60.0f || V.brace_deg < 0.0f || V.brace_deg >= 90.0f ||
                    V.stall_deg <= 0.0f || V.stall_deg >= 90.0f || V.lift_max < 0.0f ||
                    V.drag_flat <= 0.0f || V.drag_min < 0.0f || V.brace_tau <= 0.0f || V.fill_wind <= 0.0f ||
                    V.moored_tau_s <= 0.0f || V.push_n < 0.0f || V.push_speed <= 0.0f || V.ground_friction < 0.0f)
                    throw std::runtime_error(d.id + ": vessel numbers out of range");
                V.dead_deg = V.brace_deg;   // the apparent wind's dead zone, derived
                if (V.hull_fr <= 0.05f || V.wave_drag < 0.0f)
                    throw std::runtime_error(d.id + ": vessel hull_fr over 0.05 and wave_drag not negative");
                V.hull_speed = V.hull_fr * std::sqrt(9.81f * d.h);   // the hull's length is its h
            } else if (d.kind == PieceKind::Raft) {
                throw std::runtime_error(d.id + ": a raft needs a vessel block");
            }
            // ADR-011 phase 0: the override and the window bit. Both
            // are read by nothing yet, so a row that sets one changes no
            // pixel -- which is the point of deriving them a phase early.
            // THE RAILS ACROSS A WALL'S INSIDE (kBraceRise): every wall
            // with room for both of them has them, and `"brace": false` is
            // the override -- a mushroom lamp is a wall in its shape alone,
            // and a panel of glowing caps wants no joinery on its back.
            {
                const bool fits = d.kind == PieceKind::Wall &&
                                  d.h >= 2.0f * kBraceRise + kBraceDeep;
                if (sh.has("brace")) {
                    d.brace = sh.boolean("brace");
                    d.brace_set = true;
                    if (d.brace && d.kind != PieceKind::Wall)
                        throw std::runtime_error(d.id + ": only a wall has braces");
                    if (d.brace && !fits)
                        throw std::runtime_error(d.id + ": too short for two braces");
                } else {
                    d.brace = fits;
                }
                // A RAIL MAY NOT CROSS THE HOLE. It would be cut by the
                // opening on its own front face and left whole on its top,
                // its bottom and its ends -- a sawn-off stub hanging in a
                // window, which is the sort of thing that is obvious in a
                // still and invisible in every number this layer reports.
                if (d.brace && d.has_opening() &&
                    kBraceRise + 0.5f * kBraceDeep > 0.5f * (d.h - d.opening[1]))
                    throw std::runtime_error(d.id + ": shape.opening reaches the braces");
            }
            if (e.has("occludes")) { d.occludes = e.boolean("occludes"); d.occludes_set = true; }
            if (e.has("occludes_light")) d.occludes_light = e.boolean("occludes_light");
            if (e.has("station")) {
                const jsonlite::Value& st = e.at("station");
                d.station.is = true;
                d.station.name = st.string("name");
                if (st.has("level")) d.station.level = int(st.number("level"));
                if (st.has("radius_m")) d.station.radius_m = float(st.number("radius_m"));
                if (d.station.level < 1 || d.station.radius_m <= 0.0f)
                    throw std::runtime_error(d.id + ": station level >= 1 and radius_m > 0");
            }
            if (find(d.id) >= 0) throw std::runtime_error(d.id + " twice");
            // A ROOF'S COVER: thatch, named by material, laid over the plate.
            if (e.has("cover")) {
                const jsonlite::Value& cv = e.at("cover");
                if (d.kind != PieceKind::Roof45 && d.kind != PieceKind::RoofCap &&
                    d.kind != PieceKind::RoofHip && d.kind != PieceKind::RoofValley)
                    throw std::runtime_error(d.id + ": only a roof has a cover");
                const std::string cm = cv.string("material");
                d.cover = find_material(cm);
                if (d.cover < 0) throw std::runtime_error(d.id + ": cover: no material called " + cm);
                if (cv.has("course")) d.cover_course = float(cv.number("course"));
                if (cv.has("thickness")) d.cover_thickness = float(cv.number("thickness"));
                if (d.cover_course < 0.08f || d.cover_thickness <= 0.0f || d.cover_thickness > 0.5f)
                    throw std::runtime_error(d.id + ": cover course at least 0.08 m, thickness 0 to 0.5 m");
            }
            // WHICH SCANS, by kind: boards are the fallback for every role.
            for (int k = 0; k < 3; ++k)
                d.scan_primary_srgb[k] = d.scan_secondary_srgb[k] = d.scan_detail_srgb[k] =
                    d.scan_detail_b_srgb[k] = d.colour[k];
            {
                const MaterialDef& mt = m_[size_t(d.material)];
                const std::string& boards = mt.scan_boards;
                const std::string& shakes = mt.scan_shingles.empty() ? boards : mt.scan_shingles;
                const std::string& timber = mt.scan_timber.empty() ? boards : mt.scan_timber;
                switch (d.kind) {
                    case PieceKind::Wall:
                    case PieceKind::Floor: d.scan_primary = d.scan_secondary = boards; break;
                    case PieceKind::Roof45:
                    case PieceKind::RoofCap:
                    case PieceKind::RoofHip:
                    case PieceKind::RoofValley:
                        d.scan_primary = shakes;
                        d.scan_secondary = boards;
                        d.scan_detail = timber;     // the rafters
                        // A covered roof's face is its cover's, in the
                        // cover's own colour.
                        if (d.cover >= 0 && !m_[size_t(d.cover)].scan_cover.empty()) {
                            d.scan_primary = m_[size_t(d.cover)].scan_cover;
                            for (int k = 0; k < 3; ++k)
                                d.scan_primary_srgb[k] = m_[size_t(d.cover)].albedo_srgb[k];
                        }
                        break;
                    case PieceKind::Post:
                    case PieceKind::Beam: d.scan_primary = d.scan_secondary = timber; break;
                    // A STAIR wears BOTH: its treads and risers are boards
                    // laid across it, its stringers sticks running up it.
                    case PieceKind::Stair:
                    // ...and so does a GABLE: boards on both faces, and a
                    // timber laid along its top.
                    case PieceKind::Gable:
                        d.scan_primary = boards;
                        d.scan_secondary = timber;
                        break;
                    case PieceKind::Campfire:
                    case PieceKind::Spit:
                    case PieceKind::Rack: break;
                    // A RAFT names its own (the row's `scans`): the dressed
                    // timber (mast, yard, poles, tiller) and the sail on its
                    // row, the logs' bark and the rope on the detail row --
                    // each with its own tint. The material's timber unless
                    // the row says; nothing for a part it leaves out.
                    case PieceKind::Raft: {
                        d.scan_primary = timber;
                        if (e.has("scans")) {
                            const jsonlite::Value& sc = e.at("scans");
                            for (const auto& kv : sc.obj) {
                                const std::string& role = kv.first;
                                if (role == "_note") continue;
                                if (role != "timber" && role != "sail" && role != "bark" && role != "rope")
                                    throw std::runtime_error(d.id + ": scans: a raft's roles are timber, sail, bark and rope, not " + role);
                                const jsonlite::Value& one = kv.second;
                                const std::string name = one.string("scan");
                                float c[3] = {d.colour[0], d.colour[1], d.colour[2]};
                                if (one.has("colour")) parse_colour(one.string("colour"), c);
                                if (role == "timber") { d.scan_primary = name; for (int k = 0; k < 3; ++k) d.scan_primary_srgb[k] = c[k]; }
                                if (role == "sail") { d.scan_secondary = name; for (int k = 0; k < 3; ++k) d.scan_secondary_srgb[k] = c[k]; }
                                if (role == "bark") { d.scan_detail = name; for (int k = 0; k < 3; ++k) d.scan_detail_srgb[k] = c[k]; }
                                if (role == "rope") { d.scan_detail_b = name; for (int k = 0; k < 3; ++k) d.scan_detail_b_srgb[k] = c[k]; }
                            }
                        }
                        // The shader reads the rope on the detail row, so a
                        // raft with rope and no bark still claims one.
                        if (d.scan_detail.empty() && !d.scan_detail_b.empty()) d.scan_detail = d.scan_detail_b;
                        break;
                    }
                }
            }
            if (e.has("scans") && d.kind != PieceKind::Raft)
                throw std::runtime_error(d.id + ": only a raft names scans on its row (a material names a piece's)");
            const PieceDef proto = d;   // a raft's sail levels are built from it
            build_geometry(d);
            // A LIGHT MAY NOT SIT INSIDE ITS OWN PIECE. Every placed
            // piece is drawn into every local light's shadow faces --
            // including its own -- so a flame inside the wax that holds
            // it is occluded by that wax in every direction: the piece
            // glows and lights NOTHING, which reads as "it is only an
            // emitter now, with no shadow casting and no direct light".
            // Caught here rather than looked at, because a dark light is
            // indistinguishable from a dim one at a glance.
            if (d.burns() && d.light_height >= d.lo[1] && d.light_height <= d.hi[1] &&
                d.lo[0] <= 0.0f && d.hi[0] >= 0.0f && d.lo[2] <= 0.0f && d.hi[2] >= 0.0f) {
                char m[256];
                std::snprintf(m, sizeof m,
                              "%s: light.height %.3f is INSIDE the piece (%.3f to %.3f), so its "
                              "own body shadows the flame in every direction -- put it above",
                              d.id.c_str(), double(d.light_height), double(d.lo[1]),
                              double(d.hi[1]));
                throw std::runtime_error(m);
            }
            if (d.snaps.empty()) throw std::runtime_error(d.id + ": no snap points");
            // INTERACTABLE: derived from what E does with it -- a station, a
            // bed, a fire you feed, a spit -- so the next such row needs no
            // flag; `"interactable"` on a row overrides it either way.
            d.interactable = e.has("interactable") ? e.boolean("interactable")
                                                   : (d.station.is || d.bed || d.fuelled() || d.cooks());
            p_.push_back(d);
            // A RAFT IS DRAWN IN TWO PARTS (the third pass): the hull, and a
            // rig for each sail level and each step of fill, turned about the
            // mast as the yard is braced. The row's own type is the whole
            // raft stowed, for the ghost and the menu. No recipe names a
            // derived type.
            if (d.kind == PieceKind::Raft) {
                const int base = int(p_.size()) - 1;
                p_[size_t(base)].vessel_base = base;
                PieceDef hull = proto;
                hull.id = d.id + "@hull";
                hull.vessel_variant = true;
                hull.vessel_part = PieceDef::VesselPart::Hull;
                build_geometry(hull);
                p_.push_back(hull);
                const int hull_t = int(p_.size()) - 1;
                int rigs[4][PieceDef::kRigFills];
                for (int lvl = 0; lvl <= 3; ++lvl)
                    for (int f = 0; f < PieceDef::kRigFills; ++f) {
                        // A stowed sail has nothing to fill: one rig serves.
                        if (lvl == 0 && f > 0) { rigs[lvl][f] = rigs[0][0]; continue; }
                        PieceDef rig = proto;
                        rig.id = d.id + "@s" + std::to_string(lvl) + "b" + std::to_string(f);
                        rig.vessel_variant = true;
                        rig.vessel_part = PieceDef::VesselPart::Rig;
                        rig.sail = lvl;
                        rig.fill = f;
                        build_geometry(rig);
                        p_.push_back(rig);
                        rigs[lvl][f] = int(p_.size()) - 1;
                    }
                for (int t = base; t < int(p_.size()); ++t) {
                    p_[size_t(t)].vessel_base = base;
                    p_[size_t(t)].hull_type = hull_t;
                    std::memcpy(p_[size_t(t)].rig_types, rigs, sizeof rigs);
                }
            }
        }
        if (p_.empty()) throw std::runtime_error("no pieces");
    } catch (const std::exception& e) {
        error = std::string(path) + ": " + e.what();
        return false;
    }
    return true;
}

int PieceTable::find_material(const std::string& id) const {
    for (size_t i = 0; i < m_.size(); ++i)
        if (m_[i].id == id) return int(i);
    return -1;
}

int PieceTable::find(const std::string& id) const {
    for (size_t i = 0; i < p_.size(); ++i)
        if (p_[i].id == id) return int(i);
    return -1;
}

std::vector<std::string> PieceTable::scan_names() const {
    std::vector<std::string> out;
    for (const PieceDef& d : p_)
        for (const std::string* n : {&d.scan_primary, &d.scan_secondary, &d.scan_detail, &d.scan_detail_b})
            if (!n->empty() && std::find(out.begin(), out.end(), *n) == out.end()) out.push_back(*n);
    return out;
}

int PieceTable::find_station(const std::string& name) const {
    int best = -1;
    for (size_t i = 0; i < p_.size(); ++i)
        if (p_[i].station.is && p_[i].station.name == name &&
            (best < 0 || p_[i].station.level > p_[size_t(best)].station.level))
            best = int(i);
    return best;
}

}  // namespace build
}  // namespace engine
