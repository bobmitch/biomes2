#pragma once
// ---------------------------------------------------------------------------
// THE WORKBENCH AND THE BED, drawn (CLAUDE.md, "Building"): what somebody makes
// on their first days with an axe and some cord. Poles in their bark, logs split
// and hewn flat on one side, everything lashed and nothing nailed.
//
// What the layer derives (hull, lightmap, snaps, light) is the piece's BOX, as a
// chest's is; these are `draw_verts` alone. A vertex's `mat` says what it is made
// of (build.hlsl, `furniture_look`), which is also which of the row's six scans it
// reads; `tan` is its occlusion and its own tone (negative on a sawn end); `uv` is
// metres, along the grain first.
// ---------------------------------------------------------------------------
#include "engine/build/piece_table.h"

namespace engine {
namespace build {

// KEEP IN STEP WITH build.hlsl. The first six are the row's scans, in order.
constexpr float kMatStrawBed = 30.0f, kMatCloth = 31.0f, kMatBark = 32.0f, kMatCord = 33.0f,
                kMatHewn = 34.0f, kMatSkin = 35.0f, kMatLooseStraw = 36.0f, kMatFlint = 37.0f;
// A PRESS'S: dressed stone in the hide's slot and fired clay in the cloth's; plaited
// straw in the straw's; and olives, which have no scan.
constexpr float kMatStone = 38.0f, kMatClay = 39.0f, kMatPlait = 40.0f, kMatOlive = 41.0f;

void build_bench(PieceDef& d);
void build_bed(PieceDef& d);
void build_press(PieceDef& d);

}  // namespace build
}  // namespace engine
