// ---------------------------------------------------------------------------
// What the character holds, as a mesh (docs/adr-025-held-items.md).
//
// An item's mesh is in the GRIP SOCKET's frame (CharacterAnimator::
// held_matrix): the origin the middle of the hole through the fist, +Y up the
// handle on the thumb side, +Z the way an edge faces. Every vertex is weighted
// fully to CharacterRenderer::kHeldBone, so the body's own skinned draw places
// it -- the same pipelines, shadows, light and motion vectors as the body.
//
// Phase 1 has one: a plain test haft with a small wedge on its +Z side near
// the top, so a still shows both where the hand grips it and which way its
// edge faces. Phase 2 builds every tool from its items.json `held` block.
// ---------------------------------------------------------------------------
#ifndef ENGINE_CHARACTER_HELD_ITEM_H
#define ENGINE_CHARACTER_HELD_ITEM_H

#include "engine/character/character_model.h"

namespace engine {

// The test haft: `radius` its radius (the hole the fist leaves).
void build_test_haft(CharacterModel& m, float radius);

}  // namespace engine

#endif
