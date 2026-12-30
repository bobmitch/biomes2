// The records of a body's block of bones that are not joints of its own (CharacterRenderer,
// which draws them): what it holds is skinned to these. Apart, so that a held item's mesh
// can be built where nothing is drawn.
#ifndef ENGINE_CHARACTER_BONES_H
#define ENGINE_CHARACTER_BONES_H

namespace engine {
namespace bones {
constexpr unsigned kMaxJoints = 255;             // the last record of a block is the body's tint
constexpr unsigned kHeld = kMaxJoints - 2;       // ADR-025: what the right hand holds
constexpr unsigned kOff = kMaxJoints - 3;        // a shield
constexpr unsigned kBow = kMaxJoints - 4;        // a bow, in the left hand
constexpr unsigned kNock = kMaxJoints - 5;       // the middle of its string, which bends the mesh
}  // namespace bones
}  // namespace engine

#endif
