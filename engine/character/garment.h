// ---------------------------------------------------------------------------
// CLOTHES THAT ARE DRAWN: a garment cut from the body it is worn on.
//
// A garment is a row of numbers (items.json, a wear item's `garment`) and is
// made at startup for whichever character wears it. The cloth is a surface let
// out from a SMOOTHED distance field of the body: offset from the skin itself
// it was body paint, every muscle showing. That surface is cut to its hem,
// sleeves, neck and slits, its edges rolled to a thickness and whip-stitched,
// and skinned with the weights of the skin it lies over.
//
// A garment under another is cut by it the same way (`covers`): the trousers' waist
// by the tunic, the tunic's shoulders by the hood.
//
// The skin under it is LEFT OUT of the wearer's draw (`hide`), so a bend can
// never push a shoulder through; a margin inside each edge is kept. Below the
// hips the cloth hangs, and follows the thighs.
//
// Shaded by character.hlsl's classes 15 and 16 with a scan (scan_library.h).
// ---------------------------------------------------------------------------
#ifndef ENGINE_CHARACTER_GARMENT_H
#define ENGINE_CHARACTER_GARMENT_H

#include "engine/character/character_model.h"
#include "engine/character/garment_shape.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace engine {

// What a hat does to strand hair, in the wearer's bind space (hair_common.hlsli's
// h_hat, h_hood): what is over the plane is under the hat and not drawn.
struct HairHat {
    float plane[4] = {0, 0, 0, 0};   // hidden where dot(p, xyz) > w; all 0 for no hat
    float gap[4] = {0, 0, 0, 0};     // w > 0, a HOOD: only the face's oval shows (middle y, front z, half width, half height)
                                     // w < 0, a CAP's ear flaps: middle z, half width, foot y
};

struct Garment {
    CharacterModel mesh;           // the body's joints, in its order
    std::vector<uint8_t> hide;     // by the body's triangle: covered, not drawn
    HairHat hat;
    // Whether a point of what is worn UNDER it is covered, `in` metres inside its edges.
    std::function<bool(const float p[3], float in)> covers;
    // What is worn UNDER it drawn in: a trouser leg into a boot's top. None for most.
    std::function<void(float p[3])> tuck;
    float sole = 0.0f;             // how much it stands the foot off the ground
    std::string note;
};

// `scan_row`: ScanLibrary::add_row's, -1 for no scan (a plain hide then).
bool build_garment(const GarmentShape& g, const CharacterModel& body, int scan_row, Garment& out, std::string& error);

}  // namespace engine

#endif
