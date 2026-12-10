#pragma once
// ---------------------------------------------------------------------------
// Where a world point lands on a map, and back (ADR-016 decision 4).
//
// ONE function each way, used by the draw pass's constants, the Lua API and
// --map-test, so the three cannot disagree about which way is up.
//
// THE MAP IS NORTH-UP WITH EAST ON THE RIGHT, and the world is not: world +x
// is WEST and +z is SOUTH (CLAUDE.md, the view is right-handed). So screen
// right is world -x and screen up is world -z. The viewer (tools/view) draws
// +x right and +z down, a mirror image of a compass map -- which is the habit
// this header exists to stop being one line away.
// ---------------------------------------------------------------------------

namespace engine {
namespace map {

struct MapView {
    // The rect on the target, in pixels.
    float x = 0.0f, y = 0.0f, w = 1.0f, h = 1.0f;
    // The world point at the rect's middle, and metres per pixel.
    float cx = 0.0f, cz = 0.0f;
    float mpp = 10.0f;
};

inline void world_to_screen(const MapView& v, float wx, float wz, float& px, float& py) {
    px = v.x + 0.5f * v.w + (v.cx - wx) / v.mpp;   // east (-x) to the right
    py = v.y + 0.5f * v.h + (wz - v.cz) / v.mpp;   // north (-z) up
}

inline void screen_to_world(const MapView& v, float px, float py, float& wx, float& wz) {
    wx = v.cx - (px - v.x - 0.5f * v.w) * v.mpp;
    wz = v.cz + (py - v.y - 0.5f * v.h) * v.mpp;
}

}  // namespace map
}  // namespace engine
