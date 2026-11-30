#include "engine/build/piece_table.h"
#include "worldgen/assign/json_lite.h"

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

void snap(std::vector<SnapPoint>& out, float px, float py, float pz,
          float nx, float ny, float nz, float tx, float ty, float tz, float span,
          bool corner, SnapKind kind) {
    SnapPoint s;
    s.p[0] = px; s.p[1] = py; s.p[2] = pz;
    s.n[0] = nx; s.n[1] = ny; s.n[2] = nz;
    s.t[0] = tx; s.t[1] = ty; s.t[2] = tz;
    s.span = span;
    s.corner = corner;
    s.kind = kind;
    out.push_back(s);
}

}  // namespace

bool snap_mates(SnapKind a, SnapKind b) {
    if (a > b) { const SnapKind c = a; a = b; b = c; }   // the table is symmetric
    switch (a) {
        case SnapKind::Side:  return b == SnapKind::Side || b == SnapKind::End;
        case SnapKind::Foot:  return b == SnapKind::Head || b == SnapKind::Deck;
        case SnapKind::Head:  return false;              // Foot took it above
        // A FLOOR CARRIES ON FROM A RIDGE: a flat deck at the top of a
        // slope, its rim butted to the roof's high edge. Both faces are
        // vertical and both tangents run across, so it comes out level
        // with no special case.
        case SnapKind::Rim:   return b == SnapKind::Rim || b == SnapKind::Ridge;
        case SnapKind::Deck:  return false;              // Foot took it above
        case SnapKind::Slope: return b == SnapKind::Slope;
        // A ROOF CONTINUES UP THE SLOPE: an upper plate's EAVE meets the
        // ridge of the one below it, which is how two 1 m roofs make the
        // 2 m one's slope and how any run of them reaches a ridge. It was
        // missing, so a roof could only ever be put beside another or
        // nose to nose with it at an apex, and a player building a slope
        // out of 1 m pieces got whatever the solver could satisfy --
        // "the offset is real".
        //
        // A ridge takes three things now -- the plate that carries on
        // up it, the one turned half round against it (a gable), and a
        // floor's rim -- and R steps between them.
        case SnapKind::Eave:  return b == SnapKind::Ridge;
        case SnapKind::Ridge: return b == SnapKind::Apex;    // Eave and Rim took the rest
        case SnapKind::End:   return b == SnapKind::End;
        case SnapKind::Apex:  return false;                  // taken above
    }
    return false;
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
            // The four edges of the face, middle and corners. A wall joins
            // another along its sides, and sits on a floor or another wall
            // by its foot.
            const float hw = 0.5f * d.w, hh = 0.5f * d.h;
            snap(d.snaps, -hw, hh, 0.0f, -1, 0, 0, 0, 1, 0, hh, false, SnapKind::Side);
            snap(d.snaps, hw, hh, 0.0f, 1, 0, 0, 0, 1, 0, hh, false, SnapKind::Side);
            snap(d.snaps, 0.0f, 0.0f, 0.0f, 0, -1, 0, 1, 0, 0, hw, false, SnapKind::Foot);
            snap(d.snaps, 0.0f, d.h, 0.0f, 0, 1, 0, 1, 0, 0, hw, false, SnapKind::Head);
            snap(d.snaps, -hw, 0.0f, 0.0f, -1, -1, 0, 0, 1, 0, hh, true, SnapKind::Side);
            snap(d.snaps, hw, 0.0f, 0.0f, 1, -1, 0, 0, 1, 0, hh, true, SnapKind::Side);
            snap(d.snaps, -hw, d.h, 0.0f, -1, 1, 0, 0, 1, 0, hh, true, SnapKind::Side);
            snap(d.snaps, hw, d.h, 0.0f, 1, 1, 0, 0, 1, 0, hh, true, SnapKind::Side);
            break;
        }
        case PieceKind::Floor: {
            // w across, h deep, t thick, lying flat.
            const float lo[3] = {-0.5f * d.w, 0.0f, -0.5f * d.h};
            const float hi[3] = {0.5f * d.w, t, 0.5f * d.h};
            add_box(d.verts, d.idx, lo, hi);
            for (int k = 0; k < 3; ++k) { d.lo[k] = lo[k]; d.hi[k] = hi[k]; }
            const float hw = 0.5f * d.w, hd = 0.5f * d.h;
            snap(d.snaps, -hw, 0.0f, 0.0f, -1, 0, 0, 0, 0, 1, hd, false, SnapKind::Rim);
            snap(d.snaps, hw, 0.0f, 0.0f, 1, 0, 0, 0, 0, 1, hd, false, SnapKind::Rim);
            snap(d.snaps, 0.0f, 0.0f, -hd, 0, 0, -1, 1, 0, 0, hw, false, SnapKind::Rim);
            snap(d.snaps, 0.0f, 0.0f, hd, 0, 0, 1, 1, 0, 0, hw, false, SnapKind::Rim);
            snap(d.snaps, -hw, 0.0f, -hd, -1, 0, -1, 1, 0, 0, hw, true, SnapKind::Rim);
            snap(d.snaps, hw, 0.0f, -hd, 1, 0, -1, 1, 0, 0, hw, true, SnapKind::Rim);
            snap(d.snaps, -hw, 0.0f, hd, -1, 0, 1, 1, 0, 0, hw, true, SnapKind::Rim);
            snap(d.snaps, hw, 0.0f, hd, 1, 0, 1, 1, 0, 0, hw, true, SnapKind::Rim);
            // THE DECK: the top face, where something STANDS. One over each
            // rim midpoint, its tangent along that edge, so a wall's foot
            // lands on the floor's edge running the right way; and one in
            // the middle, which is the "central point" a post or a beam
            // wants and a wall across the room can use.
            snap(d.snaps, -hw, t, 0.0f, 0, 1, 0, 0, 0, 1, hd, false, SnapKind::Deck);
            snap(d.snaps, hw, t, 0.0f, 0, 1, 0, 0, 0, 1, hd, false, SnapKind::Deck);
            snap(d.snaps, 0.0f, t, -hd, 0, 1, 0, 1, 0, 0, hw, false, SnapKind::Deck);
            snap(d.snaps, 0.0f, t, hd, 0, 1, 0, 1, 0, 0, hw, false, SnapKind::Deck);
            snap(d.snaps, 0.0f, t, 0.0f, 0, 1, 0, 1, 0, 0, hw, false, SnapKind::Deck);
            // AND A FOOT UNDER EACH OF THEM: the same five points, the
            // other way up. A floor had NO socket on its underside at
            // all, so it could rest on nothing -- not a wall's head, not
            // a beam, not a post, not another floor -- and the only join
            // it had was rim to rim, which lays floors side by side on
            // one level. There was no second storey, and a player found
            // it by trying to put one on a roof.
            //
            // Five and not one, because a floor's underside is a FACE
            // and not a line: the rim feet put its EDGE on what it rests
            // on, which is what a wall's top wants, and the middle one
            // centres it, which is what a single post wants. They imply
            // different poses, so the solver picks one and R reaches the
            // others.
            snap(d.snaps, -hw, 0.0f, 0.0f, 0, -1, 0, 0, 0, 1, hd, false, SnapKind::Foot);
            snap(d.snaps, hw, 0.0f, 0.0f, 0, -1, 0, 0, 0, 1, hd, false, SnapKind::Foot);
            snap(d.snaps, 0.0f, 0.0f, -hd, 0, -1, 0, 1, 0, 0, hw, false, SnapKind::Foot);
            snap(d.snaps, 0.0f, 0.0f, hd, 0, -1, 0, 1, 0, 0, hw, false, SnapKind::Foot);
            snap(d.snaps, 0.0f, 0.0f, 0.0f, 0, -1, 0, 1, 0, 0, hw, false, SnapKind::Foot);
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
            // The eave (low edge), the ridge (high edge) and the two
            // sides. **A SIDE'S TANGENT RUNS UP THE PLATE**, not along z:
            // sliding a smaller roof along a bigger one's side has to
            // move it up the slope and keep it ON the plate, and a
            // horizontal tangent moved it sideways at a constant height,
            // which took a 1 m roof half a metre off a 2 m one's face.
            // Its span is the plate's own half-length, which is the other
            // half of the same bug: measured from the piece's BOX it came
            // out 6 cm long, because the box's extent along the slope is
            // the plate plus a share of the thickness.
            snap(d.snaps, 0.0f, 0.0f, z0, 0, 0, -1, 1, 0, 0, 0.5f * d.w, false, SnapKind::Eave);
            snap(d.snaps, 0.0f, rise, z1, 0, 0, 1, 1, 0, 0, 0.5f * d.w, false, SnapKind::Ridge);
            // The same edge with its tangent REVERSED, which is the far
            // side of a gable: see SnapKind::Apex.
            snap(d.snaps, 0.0f, rise, z1, 0, 0, 1, -1, 0, 0, 0.5f * d.w, false, SnapKind::Apex);
            // AND A FOOT, under the eave, which is what RESTS it on a
            // wall's head or a floor's deck. `Eave` used to do that job
            // as well, and could not: its normal faces along the slope,
            // so bringing it nose to nose with a head -- which faces UP
            // -- tipped the whole roof onto its back. Nobody had ever
            // snapped a roof to a wall (the hut in --build-test poses
            // its own by hand), so it had never been seen. At the
            // underside, not the plate's edge, or the roof would sink a
            // thickness into the wall and placement would refuse it.
            snap(d.snaps, 0.0f, -drop, z0, 0, -1, 0, 1, 0, 0, 0.5f * d.w, false, SnapKind::Foot);
            snap(d.snaps, x0, 0.5f * rise, 0.0f, -1, 0, 0, 0, rise / slen, d.h / slen,
                 0.5f * slen, false, SnapKind::Slope);
            snap(d.snaps, x1, 0.5f * rise, 0.0f, 1, 0, 0, 0, rise / slen, d.h / slen,
                 0.5f * slen, false, SnapKind::Slope);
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
            // Its ends are a FOOT and a HEAD, like a wall's, not two
            // `End`s: that is what stands it on a floor's deck and
            // stacks it on another post, and it is half of why a beam
            // used to stand on end.
            snap(d.snaps, 0.0f, 0.0f, 0.0f, 0, -1, 0, 1, 0, 0, 0.5f * d.w, false, SnapKind::Foot);
            snap(d.snaps, 0.0f, d.h, 0.0f, 0, 1, 0, 1, 0, 0, 0.5f * d.w, false, SnapKind::Head);
            // And its shaft takes a beam's end or a wall's seam, which is
            // what framing a wall between two posts means.
            snap(d.snaps, -0.5f * d.w, 0.5f * d.h, 0.0f, -1, 0, 0, 0, 1, 0, 0.5f * d.h, false, SnapKind::Side);
            snap(d.snaps, 0.5f * d.w, 0.5f * d.h, 0.0f, 1, 0, 0, 0, 1, 0, 0.5f * d.h, false, SnapKind::Side);
            break;
        }
        case PieceKind::Beam: {
            const float lo[3] = {-0.5f * d.w, 0.0f, -0.5f * t};
            const float hi[3] = {0.5f * d.w, d.h, 0.5f * t};
            add_box(d.verts, d.idx, lo, hi);
            for (int k = 0; k < 3; ++k) { d.lo[k] = lo[k]; d.hi[k] = hi[k]; }
            // Its ENDS run along it, so a beam joined by one of them
            // stays horizontal: a socket's normal decides the pose, and
            // a beam's own length is the direction its end faces.
            snap(d.snaps, -0.5f * d.w, 0.5f * d.h, 0.0f, -1, 0, 0, 0, 1, 0, 0.5f * d.h, false, SnapKind::End);
            snap(d.snaps, 0.5f * d.w, 0.5f * d.h, 0.0f, 1, 0, 0, 0, 1, 0, 0.5f * d.h, false, SnapKind::End);
            // Its underside and its top. A beam LIES ON posts and things
            // STAND ON it, and `End` could do neither: mating an end to a
            // deck or a post's head turns the beam's length onto that
            // face's normal, which is straight up -- so every beam stood
            // on end and looked like a short post, which is exactly how
            // this was reported.
            snap(d.snaps, 0.0f, 0.0f, 0.0f, 0, -1, 0, 1, 0, 0, 0.5f * d.w, false, SnapKind::Foot);
            snap(d.snaps, 0.0f, d.h, 0.0f, 0, 1, 0, 1, 0, 0, 0.5f * d.w, false, SnapKind::Deck);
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
    // Normals are per face already; the snap frames are unit.
    for (SnapPoint& s : d.snaps) {
        for (int w = 0; w < 2; ++w) {
            float* v = w ? s.t : s.n;
            const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (l > 1e-6f) { v[0] /= l; v[1] /= l; v[2] /= l; }
        }
    }
}

bool PieceTable::load(const char* path, std::string& error) {
    p_.clear();
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        const jsonlite::Array& list = root.array("pieces");
        for (size_t i = 0; i < list.size(); ++i) {
            const jsonlite::Value& e = list[i];
            PieceDef d;
            d.id = e.string("id");
            d.name = e.has("name") ? e.string("name") : d.id;
            if (e.has("category")) d.category = e.string("category");
            if (e.has("health")) d.health = float(e.number("health"));
            if (e.has("colour")) parse_colour(e.string("colour"), d.colour);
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
            if (d.rise < 0.0f) throw std::runtime_error(d.id + ": shape.rise must be positive");
            if (d.rise > 0.0f && d.kind != PieceKind::Roof45)
                throw std::runtime_error(d.id + ": only a roof has a rise");
            if (d.w <= 0.0f || d.h <= 0.0f || d.thickness <= 0.0f)
                throw std::runtime_error(d.id + ": shape w, h and thickness must be positive");
            if (d.health <= 0.0f) throw std::runtime_error(d.id + ": health must be positive");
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
