// ---------------------------------------------------------------------------
// A four-legged body as NUMBERS (docs/adr-017-wildlife.md decision 5): a
// creature row's `body` block in game/data/creatures.json. The skeleton, the
// skinned mesh and the gait's stride are all derived from these in
// engine/character/quadruped.cpp -- a new animal is a row, not a model.
//
// Plain data with no dependencies, so the creature table (engine/mobs, no
// GPU) can hold one and the character code can build from it.
// ---------------------------------------------------------------------------
#ifndef ENGINE_CHARACTER_QUAD_BODY_H
#define ENGINE_CHARACTER_QUAD_BODY_H

namespace engine {

struct QuadBody {
    // Metres. `length` is shoulder joint to hip joint, `height` the ground
    // to the withers, `girth` the barrel's half width (its half depth is
    // girth x depth).
    float length = 0.62f, height = 0.72f, girth = 0.21f, depth = 1.15f;
    float leg_r = 0.032f;                  // the upper leg's radius
    float neck = 0.32f, neck_r = 0.075f;   // neck length and radius
    float head = 0.25f, head_r = 0.07f;    // skull to muzzle, and its radius
    float ear = 0.10f, tail = 0.13f;
    // 0 a short coat, 1 heavy wool: inflates the barrel, the neck and the
    // upper legs and lumps them, and the shader shades it as fleece.
    float fleece = 0.0f;
    // Horns: 0 none, else each horn's length along its curl (a ram's, about
    // three quarters of a turn), with its base radius.
    float horns = 0.0f, horn_r = 0.04f;
    // How much of a pale SADDLE patch on the flanks (the mouflon ram's), 0..1.
    float saddle = 0.0f;
    // sRGB as typed (#rrggbb in the JSON).
    float coat[3] = {0.85f, 0.82f, 0.74f};
    float belly[3] = {0.82f, 0.78f, 0.70f};
    float face[3] = {0.70f, 0.58f, 0.48f};
    float muzzle[3] = {0.60f, 0.48f, 0.40f};
    float legs[3] = {0.60f, 0.50f, 0.42f};
    float saddle_c[3] = {0.90f, 0.88f, 0.82f};
    float horn[3] = {0.45f, 0.38f, 0.30f};
    float hoof[3] = {0.15f, 0.12f, 0.10f};
    float eye[3] = {0.05f, 0.03f, 0.02f};
};

}  // namespace engine

#endif
