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
          float nx, float ny, float nz, float tx, float ty, float tz, bool corner,
          SnapKind kind) {
    SnapPoint s;
    s.p[0] = px; s.p[1] = py; s.p[2] = pz;
    s.n[0] = nx; s.n[1] = ny; s.n[2] = nz;
    s.t[0] = tx; s.t[1] = ty; s.t[2] = tz;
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
        case SnapKind::Head:  return b == SnapKind::Eave;
        case SnapKind::Rim:   return b == SnapKind::Rim || b == SnapKind::Eave;
        case SnapKind::Deck:  return false;              // Foot took it above
        case SnapKind::Slope: return b == SnapKind::Slope;
        case SnapKind::Eave:  return false;              // taken above
        case SnapKind::Ridge: return b == SnapKind::Ridge;
        case SnapKind::End:   return b == SnapKind::End;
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
            snap(d.snaps, -0.5f * d.w, 0.5f * d.h, 0.0f, -1, 0, 0, 0, 1, 0, false, SnapKind::Side);
            snap(d.snaps, 0.5f * d.w, 0.5f * d.h, 0.0f, 1, 0, 0, 0, 1, 0, false, SnapKind::Side);
            snap(d.snaps, 0.0f, 0.0f, 0.0f, 0, -1, 0, 1, 0, 0, false, SnapKind::Foot);
            snap(d.snaps, 0.0f, d.h, 0.0f, 0, 1, 0, 1, 0, 0, false, SnapKind::Head);
            snap(d.snaps, -0.5f * d.w, 0.0f, 0.0f, -1, -1, 0, 0, 1, 0, true, SnapKind::Side);
            snap(d.snaps, 0.5f * d.w, 0.0f, 0.0f, 1, -1, 0, 0, 1, 0, true, SnapKind::Side);
            snap(d.snaps, -0.5f * d.w, d.h, 0.0f, -1, 1, 0, 0, 1, 0, true, SnapKind::Side);
            snap(d.snaps, 0.5f * d.w, d.h, 0.0f, 1, 1, 0, 0, 1, 0, true, SnapKind::Side);
            break;
        }
        case PieceKind::Floor: {
            // w across, h deep, t thick, lying flat.
            const float lo[3] = {-0.5f * d.w, 0.0f, -0.5f * d.h};
            const float hi[3] = {0.5f * d.w, t, 0.5f * d.h};
            add_box(d.verts, d.idx, lo, hi);
            for (int k = 0; k < 3; ++k) { d.lo[k] = lo[k]; d.hi[k] = hi[k]; }
            snap(d.snaps, -0.5f * d.w, 0.0f, 0.0f, -1, 0, 0, 0, 0, 1, false, SnapKind::Rim);
            snap(d.snaps, 0.5f * d.w, 0.0f, 0.0f, 1, 0, 0, 0, 0, 1, false, SnapKind::Rim);
            snap(d.snaps, 0.0f, 0.0f, -0.5f * d.h, 0, 0, -1, 1, 0, 0, false, SnapKind::Rim);
            snap(d.snaps, 0.0f, 0.0f, 0.5f * d.h, 0, 0, 1, 1, 0, 0, false, SnapKind::Rim);
            snap(d.snaps, -0.5f * d.w, 0.0f, -0.5f * d.h, -1, 0, -1, 1, 0, 0, true, SnapKind::Rim);
            snap(d.snaps, 0.5f * d.w, 0.0f, -0.5f * d.h, 1, 0, -1, 1, 0, 0, true, SnapKind::Rim);
            snap(d.snaps, -0.5f * d.w, 0.0f, 0.5f * d.h, -1, 0, 1, 1, 0, 0, true, SnapKind::Rim);
            snap(d.snaps, 0.5f * d.w, 0.0f, 0.5f * d.h, 1, 0, 1, 1, 0, 0, true, SnapKind::Rim);
            // THE DECK: the top face, where something STANDS. One over each
            // rim midpoint, its tangent along that edge, so a wall's foot
            // lands on the floor's edge running the right way; and one in
            // the middle, which is the "central point" a post or a beam
            // wants and a wall across the room can use.
            snap(d.snaps, -0.5f * d.w, t, 0.0f, 0, 1, 0, 0, 0, 1, false, SnapKind::Deck);
            snap(d.snaps, 0.5f * d.w, t, 0.0f, 0, 1, 0, 0, 0, 1, false, SnapKind::Deck);
            snap(d.snaps, 0.0f, t, -0.5f * d.h, 0, 1, 0, 1, 0, 0, false, SnapKind::Deck);
            snap(d.snaps, 0.0f, t, 0.5f * d.h, 0, 1, 0, 1, 0, 0, false, SnapKind::Deck);
            snap(d.snaps, 0.0f, t, 0.0f, 0, 1, 0, 1, 0, 0, false, SnapKind::Deck);
            break;
        }
        case PieceKind::Roof45: {
            // A slope: w across, rising 45 degrees over h of depth, so it
            // is h tall as well. Built as a sheared box -- two triangles
            // up the side and a quad top and bottom -- rather than a
            // rotated floor, because the eaves have to meet a wall's top
            // edge square.
            const float x0 = -0.5f * d.w, x1 = 0.5f * d.w;
            const float z0 = -0.5f * d.h, z1 = 0.5f * d.h;
            const float rise = d.h;
            // Four corners of the sloping plate, low at z0, high at z1.
            const float plate[4][3] = {{x0, 0.0f, z0}, {x1, 0.0f, z0},
                                       {x1, rise, z1}, {x0, rise, z1}};
            const float up = std::sqrt(0.5f);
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
                under[i][1] = plate[i][1] - t * 1.4142f;
                under[i][2] = plate[i][2];
            }
            quad(plate[0], plate[1], plate[2], plate[3], 0.0f, up, -up);
            quad(under[3], under[2], under[1], under[0], 0.0f, -up, up);
            quad(under[0], under[1], plate[1], plate[0], 0.0f, 0.0f, -1.0f);
            quad(plate[3], plate[2], under[2], under[3], 0.0f, 0.0f, 1.0f);
            quad(under[3], under[0], plate[0], plate[3], -1.0f, 0.0f, 0.0f);
            quad(under[1], under[2], plate[2], plate[1], 1.0f, 0.0f, 0.0f);
            d.lo[0] = x0; d.lo[1] = -t * 1.4142f; d.lo[2] = z0;
            d.hi[0] = x1; d.hi[1] = rise;         d.hi[2] = z1;
            // The eave (low edge), the ridge (high edge) and the two sides.
            snap(d.snaps, 0.0f, 0.0f, z0, 0, 0, -1, 1, 0, 0, false, SnapKind::Eave);
            snap(d.snaps, 0.0f, rise, z1, 0, 0, 1, 1, 0, 0, false, SnapKind::Ridge);
            snap(d.snaps, x0, 0.5f * rise, 0.0f, -1, 0, 0, 0, 0, 1, false, SnapKind::Slope);
            snap(d.snaps, x1, 0.5f * rise, 0.0f, 1, 0, 0, 0, 0, 1, false, SnapKind::Slope);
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
            snap(d.snaps, 0.0f, 0.0f, 0.0f, 0, -1, 0, 1, 0, 0, false, SnapKind::Foot);
            snap(d.snaps, 0.0f, d.h, 0.0f, 0, 1, 0, 1, 0, 0, false, SnapKind::Head);
            // And its shaft takes a beam's end or a wall's seam, which is
            // what framing a wall between two posts means.
            snap(d.snaps, -0.5f * d.w, 0.5f * d.h, 0.0f, -1, 0, 0, 0, 1, 0, false, SnapKind::Side);
            snap(d.snaps, 0.5f * d.w, 0.5f * d.h, 0.0f, 1, 0, 0, 0, 1, 0, false, SnapKind::Side);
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
            snap(d.snaps, -0.5f * d.w, 0.5f * d.h, 0.0f, -1, 0, 0, 0, 1, 0, false, SnapKind::End);
            snap(d.snaps, 0.5f * d.w, 0.5f * d.h, 0.0f, 1, 0, 0, 0, 1, 0, false, SnapKind::End);
            // Its underside and its top. A beam LIES ON posts and things
            // STAND ON it, and `End` could do neither: mating an end to a
            // deck or a post's head turns the beam's length onto that
            // face's normal, which is straight up -- so every beam stood
            // on end and looked like a short post, which is exactly how
            // this was reported.
            snap(d.snaps, 0.0f, 0.0f, 0.0f, 0, -1, 0, 1, 0, 0, false, SnapKind::Foot);
            snap(d.snaps, 0.0f, d.h, 0.0f, 0, 1, 0, 1, 0, 0, false, SnapKind::Deck);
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
            if (sh.has("thickness")) d.thickness = float(sh.number("thickness"));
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
