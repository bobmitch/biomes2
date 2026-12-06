#include "engine/build/piece_table.h"
#include "worldgen/assign/json_lite.h"

#include <algorithm>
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

// A log: an eight-sided tube from `a` to `b` of radius `rad`, with its two
// sawn ends capped. Smooth round the tube, flat on the ends.
void add_log(std::vector<PieceDef::Vertex>& v, std::vector<uint32_t>& idx, const float a[3],
             const float b[3], float rad, float mat = 2.0f) {
    const int sides = 8;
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
            }
            x.mat = mat;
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
        for (int k = 0; k < 3; ++k) { mid.pos[k] = o[k]; mid.nrm[k] = ax[k] * sg; }
        mid.mat = mat;
        v.push_back(mid);
        for (int s = 0; s <= sides; ++s) {
            const float ph = 6.2831853f * float(s) / float(sides);
            PieceDef::Vertex x = {};
            for (int k = 0; k < 3; ++k) {
                x.pos[k] = o[k] + (t[k] * std::cos(ph) + u[k] * std::sin(ph)) * rad;
                x.nrm[k] = ax[k] * sg;
            }
            x.mat = mat;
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

// A quad of the DRAWN mesh, wound to face `out` whatever order the corners
// come in: CLOCKWISE seen from outside is what D3D calls front here (add_box
// says why), which for a triangle (A, B, C) means (C - A) x (B - A) points
// out. One flat normal, the face's own.
void add_quad_out(std::vector<PieceDef::Vertex>& v, std::vector<uint32_t>& idx, const float a[3],
                  const float b[3], const float c[3], const float d[3], const float out[3], float mat) {
    const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const float e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
    float n[3] = {e2[1] * e1[2] - e2[2] * e1[1], e2[2] * e1[0] - e2[0] * e1[2],
                  e2[0] * e1[1] - e2[1] * e1[0]};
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
// All of it is in the roof's own frame: x across, `up` along the slope from
// the eave and `nt` the plate's outward normal, so the pitch is a parameter
// here as it is everywhere else.
void build_thatch(PieceDef& d) {
    std::vector<PieceDef::Vertex>& v = d.draw_verts;
    std::vector<uint32_t>& idx = d.draw_idx;
    // The plate, as the box mesh has it, shaded as wood (mat 0).
    for (const PieceDef::Vertex& x : d.verts) v.push_back(x);
    for (uint32_t k : d.idx) idx.push_back(k);
    const float rise = d.rise > 0.0f ? d.rise : d.h;
    const float slen = std::sqrt(rise * rise + d.h * d.h);
    const float up[3] = {0.0f, rise / slen, d.h / slen};
    const float nt[3] = {0.0f, d.h / slen, -rise / slen};
    const float z0 = -0.5f * d.h;
    auto at = [&](float x, float s, float q, float out[3]) {
        out[0] = x + nt[0] * q;
        out[1] = up[1] * s + nt[1] * q;
        out[2] = z0 + up[2] * s + nt[2] * q;
    };
    // The same bundles on every roof of a size, different between sizes.
    FireRng rng;
    rng.s ^= uint32_t(d.w * 1000.0f) * 2654435761u ^ uint32_t(slen * 1000.0f) * 40503u;
    const float e = d.cover_course, tc = d.cover_thickness;
    // Past the eave, and a little past each side: a covered roof's straw
    // hangs over its own edges, and where two roofs meet side by side the
    // overlap is one more layer, as it is on a real roof.
    const float overhang = 0.14f;
    const float side = 0.04f;
    const float tail_q = 0.012f;
    const float x0 = -0.5f * d.w - side, x1 = 0.5f * d.w + side;
    const float under[3] = {-nt[0], -nt[1], -nt[2]};
    // A BUNDLE'S PROFILE along the slope, in (s, q) -- how far up from its
    // butt, how far proud of the plate -- swept across its width with its
    // middle CROWNED higher than its edges. The butt is a rounded nose: the
    // straw is tucked in at the bottom, bulges, and rolls over onto the top,
    // which is what reads as a bundle rather than a sawn slab.
    struct Pt { float s, q; };
    for (int k = 0;; ++k) {
        const float sb = -overhang + float(k) * e;
        if (sb > slen - 0.4f * e) break;
        float xa = x0;
        while (xa < x1 - 1e-4f) {
            float xb = xa + rng.in(0.18f, 0.34f);
            if (xb > x1 - 0.09f) xb = x1;
            const float s_b = sb + rng.in(-0.022f, 0.022f);
            // The taper is short enough that the course below is still low
            // where this one's butt stands: at 2.6 courses long the step
            // showed four centimetres of its sixteen and read as shingles.
            const float s_t = (std::min)(slen, s_b + 1.3f * e);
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
            for (int c = 0; c < 3; ++c)
                for (int r = 0; r < 5; ++r)
                    at(xs[c], prof[r].s, r == 4 ? prof[r].q : prof[r].q * crown[c], pt[c][r]);
            for (int r = 0; r < 4; ++r) {
                // Outward is the profile's own normal, (-dq, ds) in (s, q).
                const float ds = prof[r + 1].s - prof[r].s, dq = prof[r + 1].q - prof[r].q;
                const float out[3] = {up[0] * -dq + nt[0] * ds, up[1] * -dq + nt[1] * ds,
                                      up[2] * -dq + nt[2] * ds};
                for (int c = 0; c < 2; ++c)
                    add_quad_out(v, idx, pt[c][r], pt[c + 1][r], pt[c + 1][r + 1], pt[c][r + 1], out, 4.0f);
            }
            // The two sides, down to the plate, where a bundle stands
            // proud of the one beside it.
            for (int c = 0; c < 3; c += 2) {
                const float out[3] = {c == 0 ? -1.0f : 1.0f, 0.0f, 0.0f};
                for (int r = 0; r < 4; ++r) {
                    float b0[3], b1[3];
                    at(xs[c], prof[r].s, 0.0f, b0);
                    at(xs[c], prof[r + 1].s, 0.0f, b1);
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
                at(xa, prof[2].s, 0.85f * th, f0);
                at(xb, prof[2].s, 0.85f * th, f1);
                at(xa, prof[2].s - hang - 0.03f, 0.85f * th - 0.35f * hang, g0);
                at(xb, prof[2].s - hang - 0.03f, 0.85f * th - 0.35f * hang, g1);
                const float ds_out[3] = {-up[0], -up[1], -up[2]};
                const float us_out[3] = {up[0], up[1], up[2]};
                const size_t first = v.size();
                add_quad_out(v, idx, f0, f1, g1, g0, ds_out, 6.0f);
                add_quad_out(v, idx, f0, f1, g1, g0, us_out, 6.0f);
                // The corners are f0 f1 g1 g0 in that order in each quad:
                // the tip pair is the last two.
                for (size_t q = first; q < v.size(); q += 4) {
                    v[q + 2].mat = 6.99f;
                    v[q + 3].mat = 6.99f;
                    // Lit as the slope is: the card lies almost along it, and
                    // lit as facing down the slope it came out nearly black.
                    for (size_t c = 0; c < 4; ++c)
                        for (int kk = 0; kk < 3; ++kk) v[q + c].nrm[kk] = nt[kk];
                }
            }
            // The underside shows only where it hangs past the eave.
            if (k == 0) {
                float b0[3], b1[3], t0[3], t1[3];
                at(xa, prof[0].s, 0.0f, b0); at(xb, prof[0].s, 0.0f, b1);
                // Only past the eave: further up it would lie on the plate.
                const float s_u = (std::min)(s_t, 0.0f);
                at(xa, s_u, 0.0f, t0); at(xb, s_u, 0.0f, t1);
                add_quad_out(v, idx, b0, b1, t1, t0, under, 4.0f);
            }
            xa = xb;
        }
    }
    // THE RAFTERS: on the 1 m lattice, half sunk into the plate's underside.
    const float t = d.thickness;
    const float rr = 0.06f;
    for (float x = x0 + 0.5f; x < x1 - 1e-3f; x += 1.0f) {
        float a[3], b[3];
        at(x, 0.0f, -t, a);
        at(x, slen, -t, b);
        add_log(v, idx, a, b, rr, 5.0f);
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
        const float* nd = x.nrm;
        if (x.mat < -1.5f && x.mat > -2.5f) nd = d.verts[0].nrm;
        else if (x.mat < -0.5f && x.mat > -1.5f) nd = laid;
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
        const float u = (std::min)(1.0f, (std::max)(0.0f, uu > 0.0f ? pu / uu : 0.0f));
        const float w = (std::min)(1.0f, (std::max)(0.0f, vv > 0.0f ? pv / vv : 0.0f));
        const Face& fa = d.faces[size_t(best)];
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
            else throw std::runtime_error(d.id + ": shape.kind is wall, floor, roof_45, post, beam, "
                                                 "campfire or stair");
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
            if (d.rise > 0.0f && d.kind != PieceKind::Roof45 && d.kind != PieceKind::Stair)
                throw std::runtime_error(d.id + ": only a roof or a stair has a rise");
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
                else throw std::runtime_error(d.id + ": placement is lattice or surface");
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
                if (d.kind != PieceKind::Roof45) throw std::runtime_error(d.id + ": only a roof has a cover");
                const std::string cm = cv.string("material");
                d.cover = find_material(cm);
                if (d.cover < 0) throw std::runtime_error(d.id + ": cover: no material called " + cm);
                if (cv.has("course")) d.cover_course = float(cv.number("course"));
                if (cv.has("thickness")) d.cover_thickness = float(cv.number("thickness"));
                if (d.cover_course < 0.08f || d.cover_thickness <= 0.0f || d.cover_thickness > 0.5f)
                    throw std::runtime_error(d.id + ": cover course at least 0.08 m, thickness 0 to 0.5 m");
            }
            // WHICH SCANS, by kind: boards are the fallback for every role.
            for (int k = 0; k < 3; ++k) d.scan_primary_srgb[k] = d.colour[k];
            {
                const MaterialDef& mt = m_[size_t(d.material)];
                const std::string& boards = mt.scan_boards;
                const std::string& shakes = mt.scan_shingles.empty() ? boards : mt.scan_shingles;
                const std::string& timber = mt.scan_timber.empty() ? boards : mt.scan_timber;
                switch (d.kind) {
                    case PieceKind::Wall:
                    case PieceKind::Floor: d.scan_primary = d.scan_secondary = boards; break;
                    case PieceKind::Roof45:
                        d.scan_primary = shakes;
                        d.scan_secondary = boards;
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
                        d.scan_primary = boards;
                        d.scan_secondary = timber;
                        break;
                    case PieceKind::Campfire: break;
                }
            }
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
            p_.push_back(d);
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
        for (const std::string* n : {&d.scan_primary, &d.scan_secondary})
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
