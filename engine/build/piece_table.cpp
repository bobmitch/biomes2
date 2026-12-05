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
             const float lo[3], const float hi[3]) {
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
    if (d.kind == PieceKind::Roof45) {
        // A ROOF'S LATTICE IS LAID OUT IN PLAN AND LIFTED ONTO THE PLATE.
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
        case PieceKind::Roof45: {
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
        d.hull.reserve(d.verts.size() * 3);
        for (const PieceDef::Vertex& x : d.verts)
            for (int k = 0; k < 3; ++k) d.hull.push_back(x.pos[k]);
        d.hull_idx.reserve(d.idx.size());
        for (size_t i = 0; i + 2 < d.idx.size(); i += 3) {
            d.hull_idx.push_back(d.idx[i]);
            d.hull_idx.push_back(d.idx[i + 2]);
            d.hull_idx.push_back(d.idx[i + 1]);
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
    if (d.kind == PieceKind::Roof45) {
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
                    for (int k = 0; k < 3; ++k) m.albedo[k] = srgb_to_linear(c[k]);
                }
                for (int k = 0; k < 3; ++k)
                    if (m.albedo[k] < 0.0f || m.albedo[k] > 1.0f)
                        throw std::runtime_error(m.id + ": albedo is a reflectance, 0 to 1");
                if (e.has("occludes_light")) m.occludes_light = e.boolean("occludes_light");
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
            else throw std::runtime_error(d.id + ": shape.kind is wall, floor, roof_45, post or beam");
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
            if (d.rise > 0.0f && d.kind != PieceKind::Roof45)
                throw std::runtime_error(d.id + ": only a roof has a rise");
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
