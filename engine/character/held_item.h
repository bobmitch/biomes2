// ---------------------------------------------------------------------------
// What the character holds, as a mesh (docs/adr-025-held-items.md).
//
// An item's mesh is in the GRIP SOCKET's frame (CharacterAnimator::
// held_matrix): the origin the middle of the hole through the fist, +Y up the
// handle on the thumb side, +Z the way an edge faces. Every vertex is weighted
// fully to CharacterRenderer::kHeldBone, so the body's own skinned draw places
// it -- the same pipelines, shadows, light and motion vectors as the body.
//
// A tool's mesh is MADE FROM ITS ROW (items.json `held`, player::HeldShape):
// a handle, a head of a closed set of kinds, and bindings, each part a
// material that picks a shading class in character.hlsl (quad_surface).
// ---------------------------------------------------------------------------
#ifndef ENGINE_CHARACTER_HELD_ITEM_H
#define ENGINE_CHARACTER_HELD_ITEM_H

#include "engine/character/character_model.h"
#include "engine/player/items.h"

namespace engine {

// The shading class a held material draws with (character.hlsl's quad
// classes: 6 wood, 7 stone, 8 copper, 9 leather, 10 embers, 11 metal, 12 worked horn).
uint32_t held_material_class(int material);

// The mesh for one item's `held` block.
void build_held(const player::HeldShape& h, CharacterModel& m);

// A shield's: planks in a round, a bound rim, a boss, and battens behind. Its own
// middle at the origin, its face along +Z, its planks along +Y; every vertex on
// CharacterRenderer::kOffBone (CharacterAnimator::shield_matrix places it).
void build_shield(const player::ShieldShape& s, CharacterModel& m);

// A bow's: its grip at the origin, limbs up and down +Y, its back (the way the arrow
// goes) along +Z, the string brace_m behind. The limbs are on kBowBone; the middle
// of the string is on kNockBone, which starts with the same matrix and is drawn back
// along -Z, and the limbs' ends go a little way with it: that is what bends it.
void build_bow(const player::BowStats& b, CharacterModel& m);

// Where a TORCH's flame sits on its own mesh, in the socket's frame: the
// middle of the top of its head (the top of the handle for any other head).
void held_flame_point(const player::HeldShape& h, float out[3]);

}  // namespace engine

#endif
