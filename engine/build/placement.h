// ---------------------------------------------------------------------------
// Where the piece in your hand would go: the ghost, the snap and whether it
// may be put there.
// (docs/adr-009-materials-recipes-construction.md, decisions 9, 9b and 9c.)
//
// SNAPPING MOVES THE GHOST AND NEVER TURNS IT. That one rule is the whole
// of it, and it is Valheim's: take the ghost's own snap points where the
// aim has put them, take the snap points of every piece near enough to
// matter, pair one with the other and translate the ghost so the two
// coincide. Which way the piece faces is the wheel's business and nobody
// else's.
//
// WHICH PAIR is three rules, each doing one job, and placement.cpp's
// step 3 has the arithmetic that forced them:
//   - a join is measured from the CROSSHAIR as well as from the ghost,
//     so pointing AT a join works as well as pointing at where the piece
//     goes -- and since the crosshair's distance does not depend on
//     which of the ghost's points mates there, the aim picks the JOIN
//     and the next rule picks the MATE;
//   - a join may not BURY the ghost in what is already built, which is
//     what stops two 2 x 2 pieces landing half over each other;
//   - of what is left, THE BIGGEST JOIN WINS -- the placement that lands
//     most of the ghost's own points on points already there, so like
//     meets like along a whole edge with no rule about edges anywhere.
//
// WHAT THAT REPLACED, and why. Snapping used to infer the pose as well as
// the place: a target piece chosen by the ray (with hysteresis so it did
// not flicker), an edge chosen by projecting the aim into that piece's own
// normalised box, a table of socket KINDS saying which edges were allowed
// to meet, a rotation solved from the two mating faces, a lattice of slots
// sliding a smaller piece along a bigger one, and R to step through the
// joins the rules would not have chosen. Every piece of that machinery was
// correct and each was built to fix something real. Together they were
// unlearnable -- hard to place common items contiguously, especially
// floors, and especially where the edge being attached to cannot be seen
// -- because a player cannot see an inferred pose coming, and the one key
// that let them override it needed them to know what the solver had
// decided in order to know how far to step from it.
//
// A translation has nothing to guess at. The ghost is where you pointed;
// it jumps to the nearest join; if that is not the join you wanted, point
// somewhere else, which is the only instruction anyone needs. The pieces'
// skeletons are a 1 m lattice with no thickness (see SnapPoint), so every
// join lands on a whole metre by construction, and a run is collinear
// because both pieces' points are.
//
// WHAT IT COSTS, honestly: you must turn the piece yourself before it will
// land the way you want. Snapping used to do that for you, when it guessed
// right. A wall across the end of a run is now a 90 degree turn of the
// wheel, and the second slope of a gable is 180 -- where R used to reach
// them. That is the trade, and it is the right way round: turning is one
// visible key with one visible effect, where R was an invisible index into
// a list only the solver could see.
//
// Support, for now (decision 11): the first piece of a structure must
// touch the real, EDITED ground, and every later one must touch a placed
// piece. Nothing propagates -- a cantilever forty metres out stands. There
// is no overlap refusal at all (decision 9c): a zero-thickness skeleton
// means a wall sinks its 12 cm into the floor it stands on, so a rule
// forbidding interpenetration would forbid the joins this exists to make.
// ---------------------------------------------------------------------------
#ifndef ENGINE_BUILD_PLACEMENT_H
#define ENGINE_BUILD_PLACEMENT_H

#include "engine/build/structures.h"

#include <functional>
#include <string>

namespace engine {
namespace build {

// Snapping on, or off. It was four modes -- auto, edge, corner, free --
// and three of them were places along an edge for the slot lattice to put
// a piece in. The lattice is the skeleton's now, so what is left is the
// only distinction a player ever meant by the key: join to what is there,
// or do not.
// Whether a piece whose foot is at `y` stands on ground at `ground`.
inline bool stands_on(float y, float ground) { return y - ground < 0.25f && y - ground > -0.6f; }

enum class SnapMode : unsigned char { Snap, Free };

const char* snap_mode_name(SnapMode m);

struct Ghost {
    bool  ok = false;             // may be placed
    int   type = -1;
    float pos[3] = {0, 0, 0};
    float rot[4] = {0, 0, 0, 1};
    bool  snapped = false;
    bool  grounded = false;       // it touches the ground itself
    uint32_t station = 0;         // the station that authorises it, 0 for none
    std::string why;              // why not, for the HUD; "" when ok

    // THE JOIN: the world point the two skeletons were brought together
    // at, which piece owned it, and how far the ghost had to move to get
    // there. The distance is what the snap radius is compared against,
    // and it is worth reporting -- a test that asserts a piece snapped
    // should be able to say it snapped from 4 cm and not from 70.
    uint32_t target = 0;
    float joint_p[3] = {0, 0, 0};
    float joint_d = 0.0f;
    // How many of the ghost's own points landed on a point already
    // there: 3 where a 2 x 2 meets a 2 x 2 along a whole edge, 1 at a
    // corner. The number the solver chose by, reported for the same
    // reason the distance is -- a test that asserts two floors tiled
    // should be able to say they met along an edge and not at a corner.
    int joint_share = 0;

    // THE POINTS IN REACH, drawn as dots with the joined one lit. This is
    // the direct answer to not being able to see what you are attaching
    // to: the old ghost drew the chosen EDGE as a bar, which said where
    // the solver had landed but nothing about where else it could have,
    // so the only way to find the next join was to walk up to it. Dots
    // show the whole lattice you are building against at once.
    static const int kMaxMarks = 128;   // four of the fullest pieces: a 2 m block has 27
    int   marks = 0;
    float mark_p[kMaxMarks][3] = {};
    bool  mark_chosen[kMaxMarks] = {};
    // The marks are a THROW'S ARC (docs/adr-027), near white: it is read over
    // torchlit grass, where the chosen joint's amber disappears.
    bool  arc = false;
};

struct Aim {
    int   type = -1;
    float eye[3] = {0, 0, 0};     // the camera
    float dir[3] = {0, 0, 1};
    float hand[3] = {0, 0, 0};    // the player's head: the reach is from here
    float reach = 5.0f;
    int   turn = 0;               // the player's own rotation, in 22.5 degree steps
    SnapMode mode = SnapMode::Snap;   // Q toggles it; Alt forces Free while held
    bool  has_ground = false;     // the terrain the ray met ...
    float ground[3] = {0, 0, 0};  // ... and where
    // The station this piece's RECIPE asks for, "" for the hands. The
    // recipe knows it and this does not, so the caller passes it.
    std::string station;
};

class Placement {
public:
    static constexpr float kTurnStep = 22.5f;
    // HOW NEAR A JOIN HAS TO BE -- to the crosshair, or to one of the
    // ghost's own points, whichever is nearer. The only tuning number
    // the snap has, and ONE MODULE is the honest value for it rather
    // than a taste: the lattice is 1 m, so a point anywhere on a piece's
    // own surface is within half a module's diagonal (0.71 m) of one of
    // that piece's joins, and a radius of a module means every surface
    // you can point at offers you its lattice. Smaller and the middle of
    // a 2 x 2 face reaches nothing; larger and it grabs at joins a whole
    // piece away. Q turns it off and Alt is a momentary override.
    static constexpr float kSnapRadius = 1.0f;

    void init(const PieceTable* t, const Structures* s) { table_ = t; str_ = s; }
    // The ground under a point, through the EDITED field.
    using GroundFn = std::function<float(float x, float z, float from_y)>;
    void set_ground(const GroundFn& g) { ground_ = g; }
    // Whether a station of this name is in reach of both the player and a
    // point -- the caller knows the recipe, this does not.
    using StationFn = std::function<uint32_t(const std::string& name, const float at[3], int& level)>;
    void set_station(const StationFn& s) { station_ = s; }
    // Still water's level, for a piece placed on WATER (a raft, ADR-023).
    void set_sea_level(float y) { sea_level_ = y; have_sea_ = true; }
    void set_snap_radius(float r) { radius_ = r > 0.0f ? r : kSnapRadius; }
    float snap_radius() const { return radius_; }

    Ghost solve(const Aim& a);

    // THE FACING CARRIES OVER, which costs nothing now that it is one
    // angle. A piece put down leaves the next one facing the same way,
    // because going on in a straight line is the commonest act in build
    // mode; only the very first piece of a session takes the player's own
    // heading. The caller folds the wheel's turn in here and zeroes it, so
    // the two cannot compound.
    void keep_facing(const float rot[4]);
    void forget_facing() { have_last_ = false; }

private:
    const PieceTable* table_ = nullptr;
    const Structures* str_ = nullptr;
    GroundFn ground_;
    StationFn station_;
    float radius_ = kSnapRadius;
    float sea_level_ = 0.0f;
    bool  have_sea_ = false;
    Ghost solve_water(const Aim& a, const PieceDef& d);
    float last_yaw_ = 0.0f;
    bool  have_last_ = false;
};

}  // namespace build
}  // namespace engine

#endif
