// ---------------------------------------------------------------------------
// THE SWING VOLUME: what one swing of a tool -- or a fist -- reaches
// (docs/gaps.md, "A swing is ONE RAY"; built 2026-12-12).
//
// A swing used to be one ray from the head along the view, and the first
// thing it met took the whole blow. A ray has no width, so a sheep low in
// the grass or a mouflon crossing the view was a few pixels the crosshair
// had to be exactly on at the impact; and one swing could only ever hit one
// thing, where a real one -- and Valheim's -- carries through everything in
// its arc.
//
// So a swing is a WEDGE: from the head, out to the tool's `reach_m`, across
// `arc_deg` of heading either side of the view and `arc_v_deg` of pitch,
// two thirds of it below the view line (what a swing is aimed at is mostly
// at or below the eye). It is sampled by a FAN of rays, each swollen to the
// tool head's radius, spaced so the swollen rays overlap at full reach and
// nothing can sit between two of them.
//
// THE RULE "THE FIRST THING IN THE WAY TAKES THE BLOW" SURVIVES AS
// OCCLUSION, per ray rather than per swing. A shape is SOLID (a wall, a
// trunk, a log) or not (a body, a sapling's leaves): along each ray every
// non-solid shape before the first solid one is reached, and the solid one
// itself, and nothing behind it. So a wall shields the creature behind it,
// two sheep side by side are both struck, and a sheep in front of a tree
// does not save the tree. The TERRAIN is solid too, but marching the field
// is dear, so it is asked lazily: only of the ray that reached each shape
// first, then the next if that was blocked, a few at most.
//
// Every OWNER -- a creature, a tree, a piece -- is struck once, however many
// of its shapes and rays reached it, and the hits come back nearest the
// centre of the swing first, so "the target" where one is still wanted (a
// chop's result, the chips) is the one under the crosshair.
//
// Pure arithmetic, no engine state: the caller gathers the shapes from each
// system and applies the blows. Which is the point -- one query every target
// kind goes through, and so the one place a hit spark, a hit pause and a hit
// sound will hang.
// ---------------------------------------------------------------------------
#ifndef ENGINE_PLAYER_SWING_VOLUME_H
#define ENGINE_PLAYER_SWING_VOLUME_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace engine {
namespace player {

struct SwingVolume {
    float origin[3] = {0, 0, 0};   // the head (the hand, in third person)
    float dir[3] = {0, 0, 1};      // the view, unit
    float reach = 2.6f;            // metres along each ray
    float arc_deg = 0.0f;          // across, in heading; 0 is the centre ray alone
    float arc_v_deg = 0.0f;        // up and down, in pitch
    float head_r = 0.15f;          // each ray's radius: the tool's head
};

// A capsule (segment a-b, radius r) or an axis-aligned box. `owner` is the
// caller's index: several shapes may share one (a sheep's barrel, neck and
// head), and the owner is struck once.
//
// A BOX MAY CARRY ITS REAL SHAPE: `tris` world-space triangles (nine floats
// each, `ntris` of them, owned by the caller for the sweep's length). Then
// the box, swollen by the head, is only the broad phase and a ray reaches
// the shape where it meets a triangle. A built piece needs this: a roof's
// box is the whole wedge of air it leans over, and a head standing in a
// roofed room is INSIDE it -- every ray of the fan was blocked at t = 0 and
// the swing chipped the roof. The triangles are not swollen by the head, so
// a thin piece (a post) can sit between two rays at full reach; pieces are
// only struck by the centre ray anyway, so that is shielding, not aim.
struct SwingShape {
    bool  box = false;
    float a[3] = {0, 0, 0}, b[3] = {0, 0, 0};
    float r = 0.0f;
    float lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
    const float* tris = nullptr;
    size_t ntris = 0;
    bool  solid = true;            // shields what is behind it along a ray
    uint32_t owner = 0;
};

struct SwingHit {
    uint32_t owner = 0;
    int   ray = 0;                 // which ray reached it (0 the centre)
    float t = 0.0f;                // how far along it
    float point[3] = {0, 0, 0};
    float off = 0.0f;              // radians from the swing's centre
    // The CENTRE RAY's first shape, solid or not, belonged to this owner:
    // what the crosshair was on. Building pieces are only struck so (see
    // land_swing), so a fight indoors does not wreck the floor and walls.
    bool  centre_first = false;
};

// Is the straight line from `from` to `to` clear of terrain? Null: always.
using SwingClear = std::function<bool(const float from[3], const float to[3])>;

// The fan's directions, centre first, three floats each, and each one's
// angle off the centre.
void swing_rays(const SwingVolume& v, std::vector<float>& dirs, std::vector<float>& off);

// Every owner the volume reaches, nearest the centre first.
std::vector<SwingHit> sweep(const SwingVolume& v, const std::vector<SwingShape>& shapes,
                            const SwingClear& clear = nullptr);

// The ray from `o` along unit `d` against a capsule / a box: the entry
// distance, 0 if `o` is already inside, < 0 for a miss.
float ray_capsule(const float o[3], const float d[3], const float a[3], const float b[3], float r);
float ray_box(const float o[3], const float d[3], const float lo[3], const float hi[3]);
// The nearest t >= 0 where the ray meets any of `n` triangles (nine floats
// each, either winding), < 0 for a miss.
float ray_tris(const float o[3], const float d[3], const float* tris, size_t n);

}  // namespace player
}  // namespace engine

#endif
