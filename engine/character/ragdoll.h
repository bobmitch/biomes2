// ---------------------------------------------------------------------------
// A body going limp (docs/adr-018-death-ragdolls-gore.md decision 5).
//
// A RagdollDef says which joints of a skeleton carry a PART -- a capsule
// from that joint to another (or out past it), with a radius and the limits
// of the joint it hangs from -- and every other joint rides on its nearest
// ancestor's part. It is per MODEL: one for each quadruped kind, built from
// its rig and its body numbers, and one for the humanoid pack.
//
// NOTHING IS AUTHORED IN A REST POSE. A ragdoll is built at the moment of
// death from the skin matrices the animator handed the renderer that frame
// (model -> world per joint): a joint's world position is its skin matrix
// applied to its BIND position, so the parts come out where the body was,
// in the pose it died in, and the joint limits are measured from that pose.
// From then on the mesh is skinned RIGIDLY from the parts:
//
//     S_j(now) = P_p(now) * P_p(death)^-1 * S_j(death)
//
// for joint j riding on part p -- so the bind poses, the animators and the
// shader never learn that anything changed. The same code serves a sheep
// and a satyr, because it never asks what a joint is for.
// ---------------------------------------------------------------------------
#ifndef ENGINE_CHARACTER_RAGDOLL_H
#define ENGINE_CHARACTER_RAGDOLL_H

#include "engine/character/character_model.h"
#include "engine/character/quad_body.h"
#include "engine/character/quadruped.h"
#include "engine/physics/physics_world.h"

#include <vector>

namespace engine {

struct RagdollDef {
    struct Part {
        int   joint = -1;          // the joint it starts at
        int   end = -1;            // ... the joint it runs to; -1: out past `joint`
        float reach = 0.0f;        // with no end joint: how far past, along its parent's bone
        float before = 0.0f;       // extended back past `joint` (a barrel's rump)
        float after = 0.0f;        // ... and on past `end` (its breast)
        float radius = 0.05f;      // metres, at the model's own scale
        float cone_deg = 45.0f, twist_deg = 20.0f;
        bool  torso = false;       // swells before it bursts (ADR-018 decision 6)
        int   parent = -1;         // derived: the part its joint's parent rides on
    };
    std::vector<Part> parts;
    std::vector<int> part_of;      // per joint: the part it rides on
    float density = 1000.0f;       // kg/m^3: a body is mostly water
    bool ok() const { return !parts.empty(); }
};

// From the quadruped rig and the numbers it was built from: the barrel,
// the neck, the head, and three parts down each leg -- 15.
bool ragdoll_def_quadruped(const CharacterModel& m, const QuadRig& rig, const QuadBody& b, RagdollDef& out);
// From the humanoid pack's joint names (the UE5 mannequin's): pelvis,
// chest, head, two parts down each arm and each leg -- 11.
bool ragdoll_def_humanoid(const CharacterModel& m, RagdollDef& out);

// The parts in the world, from this frame's skin matrices (12 floats a
// joint, model -> world, as the animators give them), drawn at `scale`.
// Also each part's world frame at that moment (12 floats a part, rigid).
void ragdoll_parts_from_skin(const RagdollDef& d, const CharacterModel& m, const float* skin, float scale,
                             std::vector<PhysicsWorld::RagdollPart>& parts, std::vector<float>& frames);

// What a joint keeps for the rest of its life: K_j = P_p(death)^-1 S_j(death).
void ragdoll_bind(const RagdollDef& d, const float* skin, const std::vector<float>& frames,
                  std::vector<float>& keep);
// This frame's skin matrices from the parts' frames now (12 a part).
// `local`, if given, is a 3 x 3 per part (9 floats, rows) applied in the
// part's own frame before it is placed: the swell and the twitch.
void ragdoll_skin(const RagdollDef& d, const std::vector<float>& keep, const float* frames_now,
                  std::vector<float>& out, const float* local = nullptr);

// A rigid frame as 12 floats (3 x 4 rows) from a position and quaternion.
void frame_from_pose(const float pos[3], const float q[4], float out[12]);

}  // namespace engine

#endif  // ENGINE_CHARACTER_RAGDOLL_H
