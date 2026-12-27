// ---------------------------------------------------------------------------
// Four-legged animals, procedural (docs/adr-017-wildlife.md decision 5): a
// skeleton and a skinned mesh BUILT FROM A QuadBody, and an animator that
// poses it from what physics and the behaviour script did.
//
// The model is an ordinary CharacterModel -- joints with inverse binds,
// CharacterVertex records -- so it draws through the character pipeline
// with no new shader stage. What it has instead of textures is a PACKED
// MATERIAL: bit 31 set, a shading class in bits 24..30 (coat, skin, horn,
// hoof, eye) and the vertex's own sRGB colour in the low 24 bits, which
// character.hlsl turns into fleece, hair, ridged horn and so on with noise
// in the model's bind space -- so the wool stays on the sheep as it walks.
//
// Model space is the character's: metres, Y up, facing +Z, its left on +X,
// feet at the origin. Every bind rotation is the identity, so a joint's
// local rotation turns it about the MODEL'S axes at rest: +X rotation tips
// anything pointing forward DOWN and anything pointing down BACK.
//
// The animator is gait-lab arithmetic, not clips: a phase advanced by
// distance over the stride (so the feet do not skate), a walk (a lateral
// sequence, each foot down 65% of the cycle), a trot (diagonal pairs, half)
// and a gallop (the hind pair then the fore pair, 40%), chosen by the
// Froude number v^2 / (g leg) and cross-faded; the head and neck by the
// script's hint (graze, alert, idle); the butt of the head as a timed
// action; and a death that rolls it on its side.
// ---------------------------------------------------------------------------
#ifndef ENGINE_CHARACTER_QUADRUPED_H
#define ENGINE_CHARACTER_QUADRUPED_H

#include "engine/character/character_model.h"
#include "engine/character/quad_body.h"

#include <cstdint>
#include <vector>

namespace engine {

// Shading classes in a packed material (character.hlsl).
enum QuadClass : uint32_t { kQuadCoat = 0, kQuadSkin = 1, kQuadHorn = 2, kQuadHoof = 3, kQuadEye = 4 };
static const uint32_t kQuadMaterialBit = 0x80000000u;

// Where the joints the animator moves are, and the proportions it needs.
struct QuadRig {
    int root = 0, hips = 1, spine = 2, chest = 3, neck = 4, head = 5, ear[2] = {6, 7}, tail = 8;
    // Per leg, top down: upper, lower, cannon, hoof. Legs 0..1 front left,
    // right; 2..3 hind left, right.
    int leg[4][4] = {{9, 10, 11, 12}, {13, 14, 15, 16}, {17, 18, 19, 20}, {21, 22, 23, 24}};
    float leg_len = 0.7f;    // the withers' height, which is what the stride goes with
    // How far a leg's upper joint is above its hoof: the radius a planted
    // hoof swings about, so its sweep matches the ground going by.
    float pivot = 0.45f;
    float girth = 0.2f;
    float height = 0.9f;     // the model's top at rest (the head)
};

// Builds the model. Never fails for a body the loader accepted.
void build_quadruped(const QuadBody& b, CharacterModel& out, QuadRig& rig);

// THE BODY AS A HIT SHAPE (the swing volume, engine/player/swing_volume.h):
// three capsules along the spine -- the barrel from rump to breast, the
// neck, and the head out to the muzzle -- in the WORLD, at the creature's
// feet and yaw and its drawn scale. A sheep is a barrel lying along its
// heading; the upright 0.3 x 0.8 m capsule it had stood on its feet, so a
// swing at the rump or the head went past it.
struct QuadHitCapsule { float a[3], b[3], r; };
// From the REST pose: a creature that is not drawn this frame, or a test.
int quad_hit_capsules(const QuadBody& b, float scale, const float feet[3], float yaw,
                      QuadHitCapsule out[3]);

class QuadAnimator {
public:
    // What the behaviour says it is doing (Mob::anim): the head and neck.
    enum Hint { kIdle = 0, kGraze = 1, kAlert = 2 };

    void bind(const CharacterModel* m, const QuadRig& rig);
    bool ready() const { return model_ != nullptr; }
    void set_scale(float s) { scale_ = s > 0.05f ? s : 1.0f; }
    float scale() const { return scale_; }
    // Its blow (docs/adr-035): up on its hind legs over a windup of `windup`
    // seconds, and over the last `leap` of them down, horns and hooves together.
    void trigger_action(float windup = 0.6f, float leap = 0.22f);
    // STAGGERED (docs/adr-033), 0 as it begins to 1 as it ends; under 0 it is
    // not. `fore`: struck from behind. The blow it was making is dropped.
    void set_stagger(float u, bool fore) { stagger_ = u; stagger_fore_ = fore; if (u >= 0.0f) action_t_ = -1.0f; }
    // Rolls onto its side and stays there.
    void die();
    bool dead() const { return dead_t_ >= 0.0f; }
    float dead_time() const { return dead_t_; }

    void update(const LocomotionInput& in, int hint);
    // 3 x 4 rows per joint, model -> world, as CharacterAnimator::skin.
    void skin(const float feet[3], float yaw, std::vector<float>& out) const;
    // quad_hit_capsules from THIS FRAME'S POSE: the head down where it
    // grazes, the barrel bobbing with the gait. `b` is the body it was
    // built from (the animator keeps only the rig).
    int hit_capsules(const QuadBody& b, const float feet[3], float yaw, QuadHitCapsule out[3]) const;

    // Instruments, for a test.
    float phase() const { return phase_; }
    int gait() const { return gait_; }                // 0 walk, 1 trot, 2 gallop
    float neck_pitch() const { return neck_now_; }    // + nose down
    float action_time() const { return action_t_; }
    // A hoof's place this frame in the model's own metres (feet at the
    // origin, facing +Z), before the placement: a planted hoof slides
    // BACKWARDS here at the speed the body goes forwards.
    bool hoof_pos(int leg, float out[3]) const;

private:
    void pose_leg(int l, float hip, float knee);
    void finish_globals();

    const CharacterModel* model_ = nullptr;
    QuadRig rig_;
    std::vector<float> local_q_, global_m_;
    float root_off_[3] = {0, 0, 0};
    float root_roll_ = 0.0f;
    float scale_ = 1.0f;
    float phase_ = 0.0f, gait_w_[3] = {1, 0, 0};
    int gait_ = 0;
    float clock_ = 0.0f, still_t_ = 0.0f;
    float neck_now_ = 0.0f, head_now_ = 0.0f;
    float action_t_ = -1.0f, action_windup_ = 0.6f, action_leap_ = 0.22f;
    float dead_t_ = -1.0f;
    float bob_ = 0.0f;
    float stagger_ = -1.0f;
    bool  stagger_fore_ = false;
};

}  // namespace engine

#endif
