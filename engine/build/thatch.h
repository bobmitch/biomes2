#pragma once
// ---------------------------------------------------------------------------
// THATCH, drawn (docs: CLAUDE.md, "Building"). A covered roof piece's straw:
// a thick soft MATTRESS over each plane of the plate, not rows of bundles.
//
//   - the CORE, smooth-shaded, its courses a low rounded step whose line
//     wanders, lumpy at three scales, with straw CARDS fraying every course;
//   - what a roof has only where it ENDS -- a deep rounded EAVE hung with
//     straw, a rolled VERGE down a gable, a block-cut RIDGE wrapped over the
//     peak and pinned with hazel rods -- each a GROUP of vertices the draw
//     shows or collapses per instance (`straw_mask`).
//
// THE GROUPS ARE THE POINT. A piece's mesh is one per TYPE and cannot know
// what stands beside it, so every 2 m piece used to carry an eave and two
// verges of its own and a roof read as a stack of trays. Now each covered
// piece says where its edges are (RoofEdge) and `find_straw_masks` asks,
// whenever the build changes, which of them another roof carries on from.
//
// Two pieces side by side must MEET: every wander and lump fades to nothing
// at an edge a neighbour may share, and a plane's courses are a whole number
// of its length with the seam half way up one, so the profile is one curve
// across the join.
// ---------------------------------------------------------------------------
#include <cstdint>
#include <vector>

#include "engine/build/piece_table.h"

namespace engine {
namespace build {

struct Placed;

struct ThatchPlane {
    // The plane's frame: `a` along the eave, `s` up the slope, `q` proud.
    float o[3], A[3], U[3], N[3];
    float slen;
    // What of the eave it covers, s up it: [lo0 + lo1 s, hi0 + hi1 s].
    float lo0, lo1, hi0, hi1;
    // Is that end an edge a neighbour shares (or a hip's or valley's line)?
    bool  lo_edge, hi_edge;
    // The group each part belongs to; -1 is "this plane has none".
    int eave, lo, hi, eave_lo, eave_hi;
};

// One HALF of a ridge or hip wrap: down plane `N` from the line P0 + D t.
// `B` is the bisector of the two planes, up.
struct ThatchWrap {
    float P0[3], D[3], N[3], B[3];
    float len;
    int   group;            // 0 is always drawn
    int   end0, end1;       // the group closing each end, -1 for none
    float ext0, ext1;       // and how far past the line that end reaches
    bool  rods;
    bool  back;             // close the peak plane (a ridge with nothing behind it)
    bool  sinks;            // thinner towards its start (a hip's, over the eave's corner)
};

struct ThatchLook { float course, thickness; uint32_t seed; };

void thatch_plane(PieceDef& d, const ThatchPlane& p, const ThatchLook& k);
void thatch_wrap(PieceDef& d, const ThatchWrap& w, const ThatchLook& k);

// How far the eave and the verge reach past the plate (m).
constexpr float kThatchEave = 0.26f;
constexpr float kThatchVerge = 0.17f;

// Which groups an instance shows, given which of its edges are OPEN.
uint32_t straw_groups(const PieceDef& d, uint32_t open);
// ...and that for every placed piece, in the list's order.
void find_straw_masks(const PieceTable& t, const std::vector<Placed>& placed, std::vector<uint16_t>& out);

}  // namespace build
}  // namespace engine
