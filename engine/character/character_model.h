// ---------------------------------------------------------------------------
// A rigged character: the packed model (tools/models/pack_character.py) and
// the procedural animation that poses it.
//
// The model is Quaternius's Universal Base Character (CC0): a UE5-mannequin
// skeleton of 65 joints, in T-pose, metres, Y up, facing +Z, its left on +X.
//
// Its clips are Quaternius's Universal Animation Library (CC0, the same joint
// names), packed by tools/models/pack_character.py and RETARGETED at load
// (AnimLibrary::load): the library's rest pose differs from each character's
// by up to 17 degrees at a joint and 8 cm in a limb, so a clip's local
// rotations are not copied; each joint's GLOBAL rotation relative to the
// library's rest is applied to the character's rest. CharacterAnimator picks
// and blends clips from what physics did -- horizontal speed, on the ground
// or not, in the water or not -- with walk, jog and sprint on one shared
// phase advanced by DISTANCE, so the feet do not skate at any speed.
//
// With no library, the animator falls back to a procedural gait: every joint
// delta a rotation about a MODEL-SPACE axis at the rest pose
// (CharacterAnimator::apply), the legs from gait-lab tables.
// ---------------------------------------------------------------------------
#ifndef ENGINE_CHARACTER_MODEL_H
#define ENGINE_CHARACTER_MODEL_H

#include "engine/character/moves.h"

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace engine {

struct CharacterVertex {
    float    pos[3];
    float    nrm[3];
    float    uv[2];
    uint8_t  joints[4];
    uint8_t  weights[4];   // sum 255
    uint32_t material;
};
static_assert(sizeof(CharacterVertex) == 44, "the packer's vertex record");

struct CharacterJoint {
    std::string name;
    int   parent = -1;      // always earlier in the list
    float t[3] = {0, 0, 0};
    float q[4] = {0, 0, 0, 1};   // x y z w
    float s[3] = {1, 1, 1};
    float inv_bind[12] = {};     // 3 x 4 rows, p' = M p
    // Derived at load: the rest pose in model space.
    float rest_q[4] = {0, 0, 0, 1};
    float rest_p[3] = {0, 0, 0};
};

struct CharacterMaterial {
    std::string name;
    float roughness = 1.0f;
    bool  double_sided = false;
};

struct CharacterModel {
    std::vector<CharacterJoint> joints;
    std::vector<CharacterVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<CharacterMaterial> materials;
    float root[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    uint32_t tex_size = 0, tex_mips = 0;
    // Per material, every mip from the largest, RGBA8: albedo (sRGB) and
    // (normal x, normal y down the texture, roughness, 1).
    std::vector<std::vector<uint8_t> > tex_a, tex_b;
    float height = 1.8f;   // the rest pose's top, metres
    // Of `indices`, those before the SCULPTED hair, which must then be last: a
    // body with strands draws no further (0: all of them are drawn).
    uint32_t bald = 0;

    // LEGS THAT STAND ON THEIR TOES (engine/character/satyr.h). The joints and
    // clips are a man's; these are where the goat's own are in the bind pose, the
    // LEFT leg's, in model space (the right's mirrored). The four leg joints'
    // inverse binds must be pure translations to them. The animator poses the
    // man's leg and then puts this one's hoof where his foot is.
    struct Digitigrade {
        bool  on = false;
        float hip[3] = {0, 0, 0}, knee[3] = {0, 0, 0}, hock[3] = {0, 0, 0}, fetlock[3] = {0, 0, 0}, hoof[3] = {0, 0, 0};
    };
    Digitigrade digi;

    bool load(const std::string& path, std::string& error);
    int  find(const char* name) const;
    // Drop the texture data once it is on the GPU.
    void release_textures() { tex_a.clear(); tex_b.clear(); tex_a.shrink_to_fit(); tex_b.shrink_to_fit(); }
};

// A clip retargeted onto one character: per frame, per CHARACTER joint, the
// local rotation (x y z w); and the pelvis's local translation, scaled by
// hip height. Joints the library lacks keep the character's rest.
struct AnimClip {
    std::string name;
    uint32_t frames = 0;
    float duration = 0.0f;
    float speed = 0.0f;     // m/s the clip covers with root motion
    float phase0 = 0.0f;    // the cycle fraction where the left foot leads
    bool  loop = false;
    std::vector<float> q;       // frames * joints * 4
    std::vector<float> pelvis;  // frames * 3
};

struct AnimLibrary {
    std::vector<AnimClip> clips;
    std::string note;
    bool load(const std::string& path, const CharacterModel& target, std::string& error);
    int  find(const char* name) const;
};

// A pose under construction: every joint's local rotation, the pelvis's
// local translation.
struct AnimPose {
    std::vector<float> q;
    float pelvis[3] = {0, 0, 0};
    void resize(size_t joints) { q.assign(joints * 4, 0.0f); }
};

// What physics did this frame: the animator's whole input.
struct LocomotionInput {
    float dt = 0.0f;
    float speed = 0.0f;       // horizontal, m/s, measured from the feet
    bool  grounded = true;
    bool  swimming = false;
    float vertical = 0.0f;    // m/s, + up
    float time = 0.0f;
    bool  torch = false;      // carrying one: the right arm holds it up
    bool  crouch = false;     // crouched: Crouch_Idle_Loop to Crouch_Fwd_Loop by speed
    bool  held = false;       // something in the right hand: its fingers are a fist (ADR-025)
    // ... and how its arm carries it (items.json held.hold_anim, a clip name;
    // null or unknown: as the clips have it), blended over the right arm by
    // hold_weight. It takes the place of the torch arm.
    const char* hold_anim = nullptr;
    float hold_weight = 1.0f;
    // A MOVE being made (moves.h) and how far through it, -1 to 1: the
    // caller's own clock, so the pose is the one of the blow it is of. Null:
    // whatever was being made eases out. `aim_pitch` is where the body is
    // looking, up positive; `held_mid` the held thing's middle, along it.
    // A clip for the WHOLE body, over everything but a held fist, `body_t`
    // seconds in (a dodge's roll). Null: none, and it eases out.
    const char* body_clip = nullptr;
    float body_t = 0.0f;
    const Move* move = nullptr;
    float move_u = -1.0f;
    float aim_pitch = 0.0f;
    float held_mid = 0.0f;
    bool  bow = false;         // a bow in the left hand: its fingers are a fist too
    bool  bow_up = false;      // ... and it is being drawn or has just been loosed
    bool  shield_up = false;   // the shield turned to the front, not out from the side (shield_matrix)
};

// What the last move solved came to, for a report.
struct MoveReport {
    float weight = 0.0f;
    float arm = 0.0f;              // shoulder to wrist, m
    float fist[3] = {0, 0, 0};     // model space
    float reach_short = 0.0f;      // m the hand's target lay past the arm
    float elbow_deg = 0.0f;        // 180 straight
    float roll_deg = 0.0f;         // the forearm's turn from palm-down, + thumb up and over
    float tilt_deg = 0.0f;         // the thing's lean in the fist from square across it
    float foot_short = 0.0f;       // m a foot's place lay past its leg
};

// What the grip socket was worked out from (ADR-025 decision 1), for a report.
struct GripReport {
    bool  ok = false;
    float hole_r = 0.0f;        // the curled fingers' joints from the hole's axis, mean, m
    float palm = 0.0f;          // the hole's centre from hand_r's origin, m
    float axis_dot_edge = 0.0f; // before squaring: how far the two directions were from square
};

class CharacterAnimator {
public:
    void bind(const CharacterModel* m, const AnimLibrary* lib = nullptr);
    bool ready() const { return model_ != nullptr; }
    bool clips() const { return lib_ != nullptr; }
    // A swing of the tool in hand: the upper body plays a clip over the
    // legs. `clip` names it (the tool's own, items.json `tool.anim`;
    // nullptr for the default axe swing) and `len` how much of it to play
    // (0 for all of it) -- UAL's Sword_Attack holds a second strike after
    // the first, which an axe should not show.
    void trigger_action(const char* clip = nullptr, float len = 0.0f);
    // Instruments: how far into the swing, and the landing; -1 when idle.
    void set_action_time(float t) { action_t_ = t; }
    // The move table was reloaded or the body put somewhere: forget the move.
    void drop_move() { mv_ = nullptr; mv_w_ = 0.0f; mv_mix_ = 0.0f; }
    // All the way into the move at once, for a still.
    void settle_move() { mv_w_ = 1.0f; mv_mix_ = 0.0f; }
    const MoveReport& move_report() const { return mv_report_; }

    // Advance the gait and pose the skeleton. Then skin() gives the bone
    // matrices for a character standing at feet (x, y, z) facing `yaw`
    // (forward (sin yaw, 0, cos yaw), as Camera's).
    void update(const LocomotionInput& in);
    // 3 x 4 rows per joint, model -> world, ready for the shader.
    void skin(const float feet[3], float yaw, std::vector<float>& out) const;
    // Where joint j is in the world, for the same placement. False for -1.
    bool joint_world(int j, const float feet[3], float yaw, float out[3]) const;
    // HOW BIG IT IS DRAWN, about its feet: the body fitted to the capsule
    // physics walks it in (the model's own top is its hair, 1.84 m on the
    // male pack, against a 1.70 m body), so a head that clears a beam in
    // physics clears it on screen too. Every placement above takes it, and
    // so do the gait's stride and speeds -- shorter legs, shorter strides,
    // or the feet skate.
    void  set_scale(float s) { scale_ = s > 0.05f ? s : 1.0f; }
    float scale() const { return scale_; }
    // HOW FAST ITS CLIPS PLAY: idling, swinging, the air, a landing, treading
    // water. Not the gait, which keeps the feet to the ground they cover.
    void  set_tempo(float k) { tempo_ = k > 0.05f ? k : 1.0f; }

    // THE GRIP SOCKET (ADR-025): a frame in hand_r's own space worked out
    // once from this model's fist (Idle_Loop's first frame) -- origin the
    // middle of the hole through the fist, +Y the handle's way out on the
    // thumb side (pinky knuckle to index knuckle), +Z the way an edge faces
    // (wrist to knuckles, squared). held_matrix gives it in the world for the
    // same placement skin() uses, as a 3 x 4 row matrix: an item's vertices
    // are in that frame. False with no clips or no right hand.
    bool held_matrix(const float feet[3], float yaw, float out[12]) const;
    const GripReport& grip_report() const { return grip_report_; }
    // Where a shield is in the world (held_item.h's build_shield frame): strapped
    // over the left forearm, facing out from the side, or the front while it is up;
    // or, `on_back`, slung between the shoulders.
    // A bow in the left fist (held_item.h's build_bow frame), and its string: across
    // the fist at rest, square to the line from the right hand while it is up. `nock`
    // is the string's matrix, drawn back to the right fist while `drawing`.
    bool bow_matrix(const float feet[3], float yaw, float brace_m, bool drawing, float bow[12], float nock[12]) const;
    bool shield_matrix(const float feet[3], float yaw, bool on_back, float out[12]) const;
    // The largest angle, degrees, between the right fingers' local rotations
    // in this frame's pose and the fist's: 0 when the fist is held exactly.
    float fist_error_deg() const;

    // A digitigrade body's hooves as posed, model space: where the sole's middle
    // is, and how far its leg fell short of it.
    bool hoof(int s, float out[3], float& shortfall) const;

    // Instruments, for a report.
    float phase() const { return phase_; }
    void  set_phase(float p) { phase_ = p - std::floor(p); }
    float run_blend() const { return run_; }
    float air_blend() const { return air_; }
    float crouch_blend() const { return crouch_; }
    float foot_drop() const { return drop_; }
    // What is worn under the foot, in the model's metres: the body stands that much higher.
    void  set_sole(float m) { sole_ = m; }

private:
    void apply(int j, const float q_model[4]);
    void finish_globals();
    void pose_procedural(const LocomotionInput& in);
    void pose_clips(const LocomotionInput& in);
    void sample(int clip, float time, AnimPose& out) const;
    void sample_phase(int clip, float phase, AnimPose& out) const;
    void compute_grip();
    // The move, over the pose in local_q_: torso, legs, arms, the grip.
    void apply_move(const LocomotionInput& in);
    void joint_q(int j, float q[4]) const;              // posed, model space
    void joint_p(int j, float p[3]) const;
    void turn_joint(int j, const float q_model[4]);     // turn it about itself, where it is posed
    void set_joint(int j, const float q_model[4]);      // give it this rotation
    // A digitigrade body's legs, from the man's as they are posed: the last
    // thing done to a pose, on the globals alone.
    void solve_digitigrade();
    void solve_arm(int s, const float target[3], const float pole[3], const float* hand_q, float roll_share);

    const CharacterModel* model_ = nullptr;
    const AnimLibrary* lib_ = nullptr;
    // Clips by role, -1 if the library lacks one.
    int c_idle_ = -1, c_walk_ = -1, c_jog_ = -1, c_sprint_ = -1, c_air_ = -1, c_land_ = -1;
    int c_swim_idle_ = -1, c_swim_fwd_ = -1, c_torch_ = -1, c_action_ = -1;
    int action_clip_ = -1;         // this swing's clip, -1 for c_action_
    float action_len_ = 0.0f;      // how much of it to play, 0 for all
    int c_crouch_idle_ = -1, c_crouch_fwd_ = -1;
    std::vector<uint8_t> upper_mask_, right_arm_mask_;
    AnimPose pose_a_, pose_b_, pose_c_;
    float idle_t_ = 0.0f, air_t_ = 0.0f, land_t_ = -1.0f, swim_t_ = 0.0f, swim_phase_ = 0.0f;
    float action_t_ = -1.0f, torch_ = 0.0f;
    float crouch_ = 0.0f, crouch_phase_ = 0.0f;
    float scale_ = 1.0f, tempo_ = 1.0f;
    bool  was_air_ = false;
    bool  pelvis_t_on_ = false;
    float pelvis_t_[3] = {0, 0, 0};
    // Per joint: this frame's local rotation, and the posed globals.
    std::vector<float> local_q_, global_m_;   // 4 per joint, 12 per joint
    float pelvis_offset_[3] = {0, 0, 0};       // model space
    float phase_ = 0.0f, move_ = 0.0f, run_ = 0.0f, air_ = 0.0f, swim_ = 0.0f;
    float drop_ = 0.0f, sole_ = 0.0f;
    // Joints the animator touches, by name, -1 if the skeleton lacks one.
    int pelvis_ = -1, spine_[3] = {-1, -1, -1}, neck_ = -1, head_ = -1;
    int thigh_[2] = {-1, -1}, calf_[2] = {-1, -1}, foot_[2] = {-1, -1}, ball_[2] = {-1, -1};
    int clav_[2] = {-1, -1}, upper_[2] = {-1, -1}, lower_[2] = {-1, -1}, hand_[2] = {-1, -1};
    std::vector<int> fingers_[2], thumbs_[2];
    // The rotation that lowers each arm from the T-pose to hanging, model space.
    float arm_down_[2][4] = {{0, 0, 0, 1}, {0, 0, 0, 1}};
    float arm_half_[2][4] = {{0, 0, 0, 1}, {0, 0, 0, 1}};   // raised half way, for a jump
    // ADR-025: the grip in hand_r's frame (3 x 4 rows), the fist it came
    // from, and the right hand's fingers (hand_r's descendants) to hold it.
    bool  grip_ok_ = false;
    float grip_[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    float shield_up_ = 0.0f;   // 0 at the side to 1 in front
    float bow_up_ = 0.0f, bow_ = 0.0f;
    std::vector<unsigned char> left_fingers_mask_;
    int   left_loop_[8] = {-1, -1, -1, -1, -1, -1, -1, -1};   // index to pinky, two joints each
    void  world_of(const float H[12], const float feet[3], float yaw, float out[12]) const;
    GripReport grip_report_;
    AnimPose fist_;
    std::vector<uint8_t> right_fingers_mask_;
    float held_ = 0.0f;
    // The move being made or easing out, and the thing's own turn and slide
    // in the fist (the socket's frame).
    const Move* mv_ = nullptr;
    float mv_u_ = 0.0f, mv_pitch_ = 0.0f, mv_mid_ = 0.0f;
    float mv_w_ = 0.0f, mv_mix_ = 0.0f;
    std::vector<float> mv_last_;      // the last solved pose, to cross from into another move
    float hoof_[2][3] = {{0, 0, 0}, {0, 0, 0}}, hoof_short_[2] = {0, 0};
    float item_q_[4] = {0, 0, 0, 1}, item_t_[3] = {0, 0, 0};
    MoveReport mv_report_;
    float hold_ = 0.0f;           // how far the arm is into hold_clip_
    int   hold_clip_ = -1;
    int   body_clip_ = -1;         // the whole-body clip, and how far into it the pose is
    float body_w_ = 0.0f, body_t_ = 0.0f;
    std::string body_name_;
    std::string hold_name_;       // the name hold_clip_ was found by
};

}  // namespace engine

#endif  // ENGINE_CHARACTER_MODEL_H
