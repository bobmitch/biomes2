// ---------------------------------------------------------------------------
// THE SATYR: the male character from the waist up, a goat from there down.
//
// Built at startup from the packed character (its torso, face, hands, skin,
// skeleton and textures), so every clip and move the player has, it has. What
// is made here:
//   - the hips, legs and tail, one smooth surface polygonised from round cones;
//   - cloven hooves, horns, ears, the reed pipes and the satchel, as tubes;
//   - the goat's own bind pose for the leg joints (CharacterModel::Digitigrade).
//
// THE LEGS ARE NOT THE CLIPS'. A goat stands on its toes: the joint a man calls
// his ankle is a hock a third of the way up. The animator poses the human leg
// as it always does and then CharacterAnimator::solve_digitigrade puts each
// hoof where that foot's ball is, so what is planted stays planted, and folds
// thigh, shank and cannon between there and the hip.
//
// Its fur, curls and beard are strand hair (hair.json, docs/adr-029): two
// grooms, one on the head and one, its PELT, on the hips. Far off, or past
// the eight bodies that wear strands, the coat's own shading stands in.
// ---------------------------------------------------------------------------
#ifndef ENGINE_CHARACTER_SATYR_H
#define ENGINE_CHARACTER_SATYR_H

#include "engine/character/character_model.h"
#include "engine/character/satyr_body.h"

#include <string>

namespace engine {

bool build_satyr(const SatyrBody& b, const CharacterModel& man, CharacterModel& out, std::string& error);

}  // namespace engine

#endif
