// ---------------------------------------------------------------------------
// What a construction piece IS: game/data/pieces.json, read at startup.
// (docs/adr-009-materials-recipes-construction.md, decisions 1b and 10.)
//
// SIZES ARE PARAMETERS, NOT TWELVE AUTHORED MESHES. The wall set alone is
// 1x1, 1x2, 2x1 and 2x2 -- width x height, so 1x2 is a metre wide and two
// tall; for floors and roofs the pair reads width x depth. Four sizes times
// wall, floor and roof is twelve rows before a second material exists, and
// twelve hand-built meshes is how a piece table becomes unmaintainable. So
// a piece is a SHAPE and its numbers, and the mesh, the collision hull and
// the SNAP POINTS are all derived from them -- a 3x1 wall is one more row
// and no code, and a snap point can never be out of step with the geometry
// it sits on because nobody typed it twice.
//
// `kind` is a closed vocabulary, as a particle kind is: wall, floor,
// roof_45, post, beam. A STATION is not a kind -- it is any piece with a
// `station` block, which is what lets a workbench be an ordinary piece that
// happens to permit building round it.
//
// EVERY KIND READS ITS NUMBERS THE SAME WAY: w across, h up, thickness
// deep, except a floor and a roof, whose h is DEPTH because they lie
// down. A post and a beam used to be the exception -- a post was square
// from `thickness` and ignored its `w`, a beam was `thickness` tall and
// ignored its `h` -- so two of the three numbers in those rows were a
// lie. A POST STANDS (h up) AND A BEAM LIES (w along), and that, with
// their sockets, is the whole difference between them.
//
// The 1 m pieces are called PANELS and the 2 m ones WALLS. That is `name`
// and `category` and nothing in the engine depends on it: they are used for
// different work (one is trim and detail, the other is a room), and a
// purely presentational split belongs in the data.
// ---------------------------------------------------------------------------
#ifndef ENGINE_BUILD_PIECE_TABLE_H
#define ENGINE_BUILD_PIECE_TABLE_H

#include <cstdint>
#include <string>
#include <vector>

namespace engine {
namespace build {

enum class PieceKind { Wall, Floor, Roof45, Post, Beam };

// WHAT SORT OF JOIN a socket makes. Without this the rule is "any edge
// point may meet any edge point", which is a correspondence the solver can
// always satisfy and often should not: a wall's SIDE mating with the wall
// before it's TOP is perfectly well defined, and it turns a run of walls
// into a staircase -- measured, in `--build-test`'s run of six, where
// walls 4 and 5 climbed a metre and flipped 180 degrees. The kind is what
// says a seam is a seam and a floor is something you stand on.
enum class SnapKind : unsigned char {
    Side,    // a vertical seam: a wall's left and right, a post's shaft
    Foot,    // the underside of something that stands up, or of a beam
    Head,    // the top of something that stands up
    Rim,     // the horizontal edge of something that lies flat
    Deck,    // the upper face of something flat: where a wall or post stands
    Slope,   // a roof's own side seam
    Eave,    // a roof's low edge
    Ridge,   // a roof's high edge
    End,     // a BEAM's end, which faces along the beam
    // THE RIDGE AGAIN, THE OTHER WAY ROUND: the same edge with the
    // tangent reversed, which is how a GABLE is said in a language that
    // can only say "normals nose to nose, tangents agree". Mating a
    // ridge to an apex turns the ghost half round about the vertical --
    // out of the frames, with nothing special-cased -- and that is
    // exactly the second slope of a gable.
    //
    // It is only ever the GHOST's. It sits exactly where the ridge
    // does, so step 2 (nearest mating socket in the target's box) ties
    // and keeps the FIRST, which is the ridge. And the solver will
    // never CHOOSE it: a gable is the one pose that is turned from its
    // target, and the rule that keeps a run facing one way prefers the
    // pose that is not. R reaches it (decision 6d).
    Apex,
};

// A NOTE ON WHAT A PAIR CAN SAY, because the roof's sockets were wrong
// for a year on the strength of not knowing it. A pair means "bring the
// normals nose to nose and let the tangents AGREE", and that fixes the
// whole rotation. So a socket's normal is a claim about which way its
// piece must TURN, not only about which face it is on -- which is why a
// beam's `End` cannot also be what rests it on a post (it would stand
// the beam up), and why a roof's `Eave` cannot also be what rests it on
// a wall (it would tip the roof onto its back). A face that SITS on
// something is a `Foot`, whatever edge it is near.
//
// Two plates nose to nose at a RIDGE is the one join that needs saying
// twice: it is the second one TURNED HALF ROUND, both normals AND both
// tangents opposed, which one pair cannot express. `Apex` is the same
// edge with its tangent reversed, which says it -- and because the
// solver will never CHOOSE a turned pose, R is what reaches it.

// Symmetric, and deliberately short. Everything not listed does not join,
// which is the point: a socket that joins everything is the rule we had.
bool snap_mates(SnapKind a, SnapKind b);

// Where two pieces may be joined. `n` points OUT of the face it is on and
// `t` runs along it, so bringing two points together means making their
// normals oppose and their tangents agree -- a correspondence, not merely a
// proximity.
struct SnapPoint {
    float p[3] = {0, 0, 0};
    float n[3] = {0, 0, 1};
    float t[3] = {1, 0, 0};
    // HALF THE LENGTH OF THE EDGE this socket is the middle of, along `t`.
    // It is what the solver slides a smaller piece along a bigger one by
    // (ADR-009 decision 9b), and it is set HERE, where w, h, rise and the
    // slope's own length are known exactly.
    //
    // It used to be measured from the piece's axis-aligned BOX at solve
    // time. That is exact whenever the edge runs along a model axis,
    // which is every edge of a wall, a floor, a post and a beam -- and
    // wrong for a ROOF's sloping side, where the box's extent along the
    // slope is the plate's length PLUS a share of the thickness. Nobody
    // can type a span that disagrees with the geometry, because both come
    // from the same three numbers a line apart.
    float span = 0.5f;
    bool  corner = false;      // an end of an edge rather than its middle
    SnapKind kind = SnapKind::Side;
};

// A station's reach (ADR-009 decision 10): a piece with one of these lets
// things be built within `radius_m` of it.
struct StationDef {
    bool  is = false;
    std::string name;          // what a recipe's `station` names
    int   level = 1;
    float radius_m = 50.0f;
};

struct PieceDef {
    std::string id;
    std::string name;
    std::string category;      // "building/walls", ... the build menu's grouping
    PieceKind kind = PieceKind::Wall;
    float w = 1.0f, h = 1.0f;  // metres: width x height (wall) or width x depth (floor, roof)
    // A ROOF'S RISE over its depth, 0 meaning "the same as the depth",
    // which is the 45 degrees the kind is named for. A 2 x 2 plate that
    // rises 1 is 26.6 degrees, and every socket, the mesh and the hull
    // follow from it: the pitch is a PARAMETER like every other number
    // here, so a shallower roof is one more row and no code.
    float rise = 0.0f;
    float thickness = 0.12f;
    float health = 200.0f;
    float colour[3] = {0.45f, 0.31f, 0.18f};   // sRGB as typed
    StationDef station;
    std::vector<SnapPoint> snaps;

    // The model's own axis-aligned bounds, origin at the middle of its
    // FOOT (so a wall stands on y 0 and a floor lies at y 0).
    float lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
    // The drawn mesh, and the hull the merged cell collider is built from
    // (the same box, wound for Jolt). Model space.
    struct Vertex { float pos[3]; float nrm[3]; };
    std::vector<Vertex> verts;
    std::vector<uint32_t> idx;
    std::vector<float> hull;        // xyz triples
    std::vector<uint32_t> hull_idx;
};

class PieceTable {
public:
    bool load(const char* path, std::string& error);
    int find(const std::string& id) const;     // -1 if none
    const PieceDef& operator[](int i) const { return p_[size_t(i)]; }
    int size() const { return int(p_.size()); }
    bool valid(int i) const { return i >= 0 && i < size(); }
    // The station of this name with the highest level, or -1.
    int find_station(const std::string& name) const;

private:
    void build_geometry(PieceDef& d);
    std::vector<PieceDef> p_;
};

}  // namespace build
}  // namespace engine

#endif
