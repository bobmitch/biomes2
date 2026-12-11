#pragma once
// ---------------------------------------------------------------------------
// Where a world point lands on a map, and back (ADR-016 decision 4).
//
// ONE function each way, used by the draw pass's constants, the Lua API and
// --map-test, so the three cannot disagree about which way is up.
//
// THE MAP FOLLOWS THE 3D VIEW, and that is the only thing it can follow. Up
// is world -z ("north", the sky's naming) and RIGHT IS WORLD +x, because
// Camera::basis puts +x on the screen's right when the camera faces -z: what
// is on the player's right in the game is on the right of their arrow on the
// map, and turning right with the mouse turns the arrow clockwise.
//
// The first version put +x on the LEFT, because the sky named +x "west"
// (sky.cpp) and a compass map has east on the right. A player reported the
// arrow turning the wrong way: the view and the sky disagreed about
// handedness, and a map that obeyed the sky was a mirror image of the world
// the player walks through. The SKY was the one that was wrong, and is
// mirrored now (+x east); --map-test derives the map's direction from
// Camera::basis and checks that the sun rises on the map's east side.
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
    px = v.x + 0.5f * v.w + (wx - v.cx) / v.mpp;   // +x to the right
    py = v.y + 0.5f * v.h + (wz - v.cz) / v.mpp;   // -z up
}

inline void screen_to_world(const MapView& v, float px, float py, float& wx, float& wz) {
    wx = v.cx + (px - v.x - 0.5f * v.w) * v.mpp;
    wz = v.cz + (py - v.y - 0.5f * v.h) * v.mpp;
}

}  // namespace map
}  // namespace engine
