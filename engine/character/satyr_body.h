// ---------------------------------------------------------------------------
// A satyr's body as NUMBERS: a creature row's `body` block (creatures.json)
// where its `model` is "satyr". Plain data, as quad_body.h is, so the creature
// table can hold one; engine/character/satyr.cpp builds from it.
// ---------------------------------------------------------------------------
#ifndef ENGINE_CHARACTER_SATYR_BODY_H
#define ENGINE_CHARACTER_SATYR_BODY_H

namespace engine {

struct SatyrBody {
    float horns = 0.40f;            // each horn's length along its curve, m
    float horn_r = 0.026f;          // and its radius at the root
    float ear = 0.115f;             // m
    bool  pipes = true;             // reed pipes on a cord round the neck
    bool  satchel = true;           // a strap over the left shoulder, a bag at the right hip
    // sRGB as typed (#rrggbb in the JSON).
    float coat[3] = {0.40f, 0.27f, 0.17f};
    float dark[3] = {0.13f, 0.09f, 0.07f};    // down the front of the thighs and shins
    float shank[3] = {0.45f, 0.26f, 0.14f};   // the lower legs, redder
    float horn[3] = {0.42f, 0.35f, 0.27f};
    float hoof[3] = {0.13f, 0.12f, 0.12f};
    float skin[3] = {0.66f, 0.44f, 0.33f};    // the ears'
};

}  // namespace engine

#endif
