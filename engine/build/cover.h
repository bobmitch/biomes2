// ---------------------------------------------------------------------------
// IS A PLACE UNDER COVER? One rule for everything that asks: a workbench is
// only used under cover, and rain puts out a fire that has none.
//
// ROOF AND WALLS, measured by rays against the pieces' own boxes (the build
// BVH, so exact at any wall thickness and wherever the player is):
//   - 5 rays straight UP over the piece's footprint. Five and not one, or a
//     beam overhead would be a roof; one may miss, since a ray up the seam
//     between two abutting boxes finds neither.
//   - 24 rays round the HORIZON, a direction closed if either of two heights
//     meets something. A SHARE of the circle and not "three of four sides",
//     because sides need a frame, and neither the piece's nor the world's is
//     the building's: against four fixed directions an open corner passes or
//     fails by how the bench happens to be turned. From the middle of a room
//     one side in four is a quarter of the circle, so three walls are 75%
//     and a two-walled corner 50%, or 65% pushed right into it; `walls` (0.7) stands between them.
//     Doorways and windows cost what they subtend.
//
// ROCK COUNTS TOO (the caller's `solid`, the edited terrain): a cave roof
// keeps the rain off and a dugout has walls. But only within `rock_m` to the
// side, or any gentle hillside 20 m off would be a wall -- unless the roof
// itself is rock, when this is a cave and its walls may be as far as a
// built room's.
// ---------------------------------------------------------------------------
#ifndef ENGINE_BUILD_COVER_H
#define ENGINE_BUILD_COVER_H

#include "engine/build/structures.h"

#include <cstdint>
#include <functional>
#include <unordered_map>

namespace engine {
namespace build {

struct Cover {
    float roof = 0.0f;    // share of the upward rays that met something
    float walls = 0.0f;   // share of the horizon closed
    bool roofed = false, walled = false;
    bool ok() const { return roofed && walled; }
};

class CoverCheck {
public:
    // Is this point inside the terrain, edits included?
    typedef std::function<bool(const float p[3])> SolidFn;
    void set_solid(SolidFn fn) { solid_ = fn; }

    // The cover over a placed piece, remembered until a piece or the ground
    // changes (`ground_gen`, the edit store's generation).
    const Cover& at(const Structures& s, const Placed& q, uint64_t ground_gen);
    // Would `at` answer from memory? A caller with many to ask spreads them.
    bool fresh(const Structures& s, uint32_t id, uint64_t ground_gen) const;

    // The measurement itself, over `foot` with the piece's top at `top`
    // metres above it.
    Cover measure(const Structures& s, const CoverRule& r, const float foot[3], float top) const;

private:
    struct Entry { Cover c; uint64_t gen = 0, ground = 0; };
    std::unordered_map<uint32_t, Entry> memo_;
    SolidFn solid_;
};

}  // namespace build
}  // namespace engine

#endif
