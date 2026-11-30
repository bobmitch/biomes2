// ---------------------------------------------------------------------------
// Where the piece in your hand would go: the ghost, the snap and whether it
// may be put there.
// (docs/adr-009-materials-recipes-construction.md, decisions 9 and 9b.)
//
// TARGET FIRST, NOT SOCKET FIRST. Edge to edge is what building IS, so it
// is the path rather than one outcome of a nearest-socket search:
//
//   1. pick the TARGET PIECE by the ray -- the piece it hits, else the
//      piece of closest approach. A piece is a metre or two across and
//      stable under camera jitter; one socket out of thirteen is not;
//   2. pick the EDGE by projecting the aim into that piece's OWN frame --
//      the nearest mating socket in NORMALISED local coordinates (a
//      wall's left, right, top or bottom; a floor's four rims, its deck
//      edges and its middle), which is a competition among four or five
//      sockets on ONE piece rather than among every socket in reach;
//   3. place in the TARGET'S FRAME, one module along that edge.
//
// Step 3 is the point. Each piece is exactly a module from its parent, in
// its parent's frame, so a run is collinear and coplanar BY CONSTRUCTION
// rather than by every join happening to choose well. The ground is not
// consulted at all, which is what stops a run climbing a slope: the player
// was never pointing at the ground.
//
// EDGE VERSUS CORNER IS CONTINUOUS: how far ALONG the chosen edge you
// point decides it, and THE GHOST'S OWN EDGES LAND ON THE TARGET'S GRID.
// The slots run from flush at the low end, one whole module of the GHOST
// apart, clamped so it cannot hang off: two equal pieces have exactly one
// -- centred, which is a run -- and a 1 m panel on a 2 m wall has TWO,
// each filling one half of it. A half-module step from the MIDDLE gave
// that panel a third slot straddling both halves, which is the easiest
// one to point at and lines up with nothing. Q overrides it (`edge`
// forces the middle, `corner` the end) and turns snapping off.
//
// Snapping SETS THE ORIENTATION -- the ghost takes the pose the joint
// implies, preferring the one nearest its target's, so a run keeps one
// facing -- and the player's own turn is then applied in 22.5 degree steps
// ABOUT THE WORLD VERTICAL. One axis for now: a wall, a floor, a post and
// a beam all want yaw and only a roof's pitch will want another.
//
// WITH NOTHING IN REACH, THE LAST PIECE'S FACING CARRIES OVER (and the
// wheel's own turn is folded into it and reset, so the two cannot
// compound). Only the very first piece of a session faces the player.
// Going on in a straight line is the commonest act in build mode, and
// re-dialling the wheel back to where it was after every placement is a
// tax on it.
//
// Support, for now (decision 11): the first piece of a structure must touch
// the real, EDITED ground, and every later one must touch a placed piece.
// Nothing propagates -- a cantilever forty metres out stands.
// ---------------------------------------------------------------------------
#ifndef ENGINE_BUILD_PLACEMENT_H
#define ENGINE_BUILD_PLACEMENT_H

#include "engine/build/structures.h"

#include <functional>
#include <string>

namespace engine {
namespace build {

// WHICH JOIN the aim may make (Q in build mode). Every mode runs the same
// solver; they differ only in where along the chosen edge the join sits,
// which is why adding one is a line and not a second code path.
//   auto    from the aim: the middle, flush, or a step between
//   edge    always the middle of the target's edge
//   corner  always flush with its end
//   free    no snapping; the ghost follows the aim and the ground
enum class SnapMode : unsigned char { Auto, Edge, Corner, Free };

const char* snap_mode_name(SnapMode m);

struct Ghost {
    bool  ok = false;             // may be placed
    int   type = -1;
    float pos[3] = {0, 0, 0};
    float rot[4] = {0, 0, 0, 1};
    bool  snapped = false;
    int   candidates = 0;         // every join these two pieces could make
    int   candidate = -1;         // which of them is chosen, -1 for none
    bool  grounded = false;       // it touches the ground itself
    uint32_t station = 0;         // the station that authorises it, 0 for none
    std::string why;              // why not, for the HUD; "" when ok

    // THE JOINT, for drawing it (decision 9b, D). NOT THE SOCKET CLOUD:
    // the edge that was chosen, lit, and the target's other usable edges,
    // faint. Thirteen dots per piece is clutter, and it would advertise a
    // model the solver no longer uses. Every snapping fault so far was
    // found by a test rather than by looking, which is the real reason
    // this is here at all.
    //
    // The bars are worked out HERE, where the frame and quaternion maths
    // already live, so the renderer only has to instance them: a unit bar
    // scaled by (half, thin, thin) and posed by `rot`, whose local x runs
    // along the edge.
    // A floor offers 14 mating edges to another floor. At 8 the rest
    // were silently not drawn.
    static const int kMaxEdges = 16;
    uint32_t target = 0;          // the piece joined, 0 for none
    int   target_edge = -1;       // which of its sockets
    float joint_p[3] = {0, 0, 0}; // where the two meet, in the world
    float joint_t[3] = {1, 0, 0}; // along the mating edges
    float joint_half = 0.0f;      // half the length of the shorter of them
    int   edges = 0;
    float edge_p[kMaxEdges][3] = {};
    float edge_rot[kMaxEdges][4] = {};
    float edge_half[kMaxEdges] = {};
    bool  edge_chosen[kMaxEdges] = {};
};

struct Aim {
    int   type = -1;
    float eye[3] = {0, 0, 0};     // the camera
    float dir[3] = {0, 0, 1};
    float hand[3] = {0, 0, 0};    // the player's head: the reach is from here
    float reach = 5.0f;
    int   turn = 0;               // the player's own rotation, in 22.5 degree steps
    SnapMode mode = SnapMode::Auto;   // Q cycles it; Alt forces Free while held
    bool  has_ground = false;     // the terrain the ray met ...
    float ground[3] = {0, 0, 0};  // ... and where
    // The station this piece's RECIPE asks for, "" for the hands. The
    // recipe knows it and this does not, so the caller passes it.
    std::string station;
};

class Placement {
public:
    // How far off the ray a piece may be and still be the target.
    static constexpr float kTargetRadius = 2.5f;
    static constexpr float kTurnStep = 22.5f;
    // How much better a new target or edge must be before it takes over
    // from the one already chosen. Without it the ghost flickers between
    // two joints as the camera breathes.
    static constexpr float kHoldTarget = 0.5f;    // metres of score
    static constexpr float kHoldEdge = 0.25f;     // of the normalised box
    // How deep two pieces may overlap before it is refused: a hair, so
    // coincident faces are fine and a wall through a wall is not.
    static constexpr float kOverlapSlack = 0.08f;
    // How many (target edge, ghost socket) pairs are listed at once.
    // A FLOOR AIMED AT A FLOOR MAKES 66 -- four rims to four rims, five
    // decks to five feet and five feet to five decks -- so 64 was over
    // the day the floor got an underside, and the truncation is at the
    // END of the list: the last joins become unreachable by R, and if
    // the AIM lands on one of those edges the default is never found
    // and the ghost does not snap at all. --build-test counts every
    // ordered pair in the table against this, so the next piece cannot
    // quietly go over it either.
    static const int kMaxJoins = 256;

    void init(const PieceTable* t, const Structures* s) { table_ = t; str_ = s; }
    // The ground under a point, through the EDITED field.
    using GroundFn = std::function<float(float x, float z, float from_y)>;
    void set_ground(const GroundFn& g) { ground_ = g; }
    // Whether a station of this name is in reach of both the player and a
    // point -- the caller knows the recipe, this does not.
    using StationFn = std::function<uint32_t(const std::string& name, const float at[3], int& level)>;
    void set_station(const StationFn& s) { station_ = s; }

    Ghost solve(const Aim& a);
    // Forget the held target: once a piece has been placed or taken away,
    // what is under the crosshair is a different world.
    void release() { hold_target_ = 0; hold_edge_ = -1; cycle_ = 0; }
    // R STEPS THROUGH THE JOINS this pair of pieces could make. The aim
    // and the pose rule choose one; this is how many places on from it
    // to take, which is what lets a player reach a join the rules would
    // not have picked -- the gable at a ridge being the one that forced
    // it (ADR-009 decision 6d: the second slope is the first turned half
    // round, and the solver prefers the pose that is NOT turned).
    void cycle_joint(int d) { cycle_ += d; }
    int  cycled() const { return cycle_; }
    // THE FACING CARRIES OVER. A piece put down sets the pose the next
    // FREE one starts from, because the common thing is to go on in a
    // straight line and re-dialling the wheel back to where it was after
    // every placement is a tax on the commonest act in build mode. A
    // snapped piece still takes its target's frame -- it has a better
    // answer -- so this only decides what happens with nothing in reach.
    void keep_facing(const float rot[4]) {
        for (int k = 0; k < 4; ++k) last_rot_[k] = rot[k];
        have_last_ = true;
    }
    void forget_facing() { have_last_ = false; }

private:
    const PieceTable* table_ = nullptr;
    const Structures* str_ = nullptr;
    GroundFn ground_;
    StationFn station_;
    uint32_t hold_target_ = 0;
    int hold_edge_ = -1;
    int cycle_ = 0;
    uint32_t cycle_target_ = 0;
    float last_rot_[4] = {0, 0, 0, 1};
    bool  have_last_ = false;
};

}  // namespace build
}  // namespace engine

#endif
