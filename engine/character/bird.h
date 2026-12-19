// ---------------------------------------------------------------------------
// Aetos Dios, the eagle (docs/adr-022-guide-and-hermit.md decision 5): a
// skeleton and a skinned mesh BUILT FROM A BirdBody, as the four-legged
// animals are built from a QuadBody (quadruped.h), and an animator that is
// arithmetic rather than clips.
//
// Model space is the character's: metres, Y up, facing +Z, its left on +X,
// feet at the origin. The REST pose is the bird FLYING LEVEL with its wings
// spread and its legs hanging: every bind rotation is the identity, so a
// joint's local rotation turns it about the MODEL'S axes. Perched, the whole
// body tips nose-up about the pelvis and the legs are turned back to stand
// under it.
//
// The surface is a packed material (proc_body.h) of class FEATHER (5):
// uv.x counts rows of feathers along the surface (character.hlsl shades each
// row's tip darker and its fringe pale, so the coat reads as overlapping
// feathers), uv.y is the flight feathers' barring coordinate, or < 0 for
// none. The cere and the feet are SKIN (1), the beak and the talons HOOF
// (3, glossy keratin), the eyes EYE (4).
//
// The poses (ADR-022 decision 5): PERCH (wings folded, the head turning in
// quick steps and holding), SOAR (wings set in a shallow V), FLAP (a cycle
// at a frequency of its own), GLIDE (swept back), FLARE (landing: body up,
// wings forward and raised, tail fanned down, feet reaching) and TAKEOFF
// (a crouch, then hard downstrokes). Talking opens the beak on each word.
// The animator cross-fades between them over a fraction of a second.
// ---------------------------------------------------------------------------
#ifndef ENGINE_CHARACTER_BIRD_H
#define ENGINE_CHARACTER_BIRD_H

#include "engine/character/character_model.h"

#include <string>
#include <vector>

namespace engine {

// The eagle's shading class in a packed material (character.hlsl).
static const uint32_t kBirdFeather = 5u;

// A bird as NUMBERS, at its real size; the drawn scale is the caller's.
// game/data/guide.json's `body` block.
struct BirdBody {
    float span = 2.1f;          // wing tip to wing tip, spread
    float length = 0.86f;       // beak tip to tail tip
    float body_r = 0.12f;       // the body's half width at its widest
    float head_r = 0.055f;
    float beak = 0.08f;         // the upper mandible's length
    float tail = 0.30f;         // its length behind the rump
    float tail_w = 0.30f;       // the fan's width at its end
    float leg = 0.38f;          // the pelvis' height standing
    float chord = 0.40f;        // the wing's depth at the wrist
    int   primaries = 6;        // the fingered feathers at each tip
    // sRGB.
    float body_c[3] = {0.29f, 0.20f, 0.13f};
    float nape[3] = {0.80f, 0.58f, 0.24f};     // the golden crown and nape
    float flight[3] = {0.17f, 0.13f, 0.09f};   // primaries and secondaries
    float bar[3] = {0.52f, 0.49f, 0.43f};      // the grey bars across them
    float tail_c[3] = {0.33f, 0.27f, 0.20f};
    float legs_c[3] = {0.50f, 0.38f, 0.24f};   // the feathered "trousers"
    float cere[3] = {0.92f, 0.72f, 0.20f};     // the beak's base, and the feet
    float beak_c[3] = {0.22f, 0.21f, 0.20f};
    float talon[3] = {0.08f, 0.07f, 0.06f};
    float eye[3] = {0.70f, 0.45f, 0.10f};
};

// Reads guide.json's `body` block (and its `scale`, the drawn size against
// the real one). False and `error` on a malformed file; a missing file
// leaves the defaults and returns false.
bool load_bird_body(const char* path, BirdBody& b, float& scale, std::string& error);

struct BirdRig {
    int root = 0, pelvis = 1, chest = 2, neck = 3, head = 4, jaw = 5, tail = 6;
    int wing[2][3] = {{7, 8, 9}, {10, 11, 12}};   // left, right: shoulder, elbow, wrist
    int leg[2][3] = {{13, 14, 15}, {16, 17, 18}}; // left, right: hip, ankle, foot
    float pelvis_y = 0.4f;   // the pelvis' height at rest
    float height = 0.6f;     // the rest pose's top
};

void build_bird(const BirdBody& b, CharacterModel& out, BirdRig& rig);

class BirdAnimator {
public:
    enum Pose { kPerch = 0, kSoar = 1, kFlap = 2, kGlide = 3, kFlare = 4, kTakeoff = 5, kPoses = 6 };
    static const char* pose_name(int p);
    static int pose_from(const std::string& name);   // -1 for none

    void bind(const CharacterModel* m, const BirdRig& rig);
    bool ready() const { return model_ != nullptr; }
    void set_scale(float s) { scale_ = s > 0.05f ? s : 1.0f; }
    float scale() const { return scale_; }
    // Wingbeats a second at the model's own size (a bigger bird is drawn
    // bigger, not flapped slower: the caller says).
    void set_flap_hz(float hz) { flap_hz_ = hz > 0.1f ? hz : 0.1f; }
    // Straight into a pose with no cross-fade (a still, a test).
    void snap(int pose);

    // A frame: `dt` seconds, the pose wanted, and whether it is speaking
    // (the beak works).
    void update(float dt, int pose, bool talking);
    // 3 x 4 rows per joint, model -> world: the feet at `origin`, turned
    // `yaw` about y (0 faces +z), then pitched (+ nose down) and rolled
    // (+ left wing down) about the pelvis -- a flying bird banks.
    void skin(const float origin[3], float yaw, float pitch, float roll, std::vector<float>& out) const;

    // Instruments, for a test.
    float weight(int pose) const { return pose >= 0 && pose < kPoses ? w_[pose] : 0.0f; }
    float flap_phase() const { return flap_; }
    float jaw_open() const { return jaw_now_; }
    float head_yaw() const { return head_yaw_now_; }
    // A joint's place this frame in the model's own metres.
    bool joint_pos(int j, float out[3]) const;
    const BirdRig& rig() const { return rig_; }

private:
    struct Params {
        float body_pitch = 0, root_y = 0;
        float sh_x = 0, sh_y = 0, sh_z = 0, el_y = 0, el_z = 0, wr_y = 0, wr_z = 0;
        float tail_x = 0, hip_x = 0, ankle_x = 0, foot_x = 0;
        float neck_x = 0, head_x = 0;
        // How much of the wing's DEPTH is left (1 spread): folded, the
        // feathers slide over each other and the wing narrows to a blade,
        // which a rigid membrane can only do by being scaled across its chord.
        float chord = 0;
    };
    Params pose_params(int pose) const;
    void finish_globals();

    const CharacterModel* model_ = nullptr;
    BirdRig rig_;
    std::vector<float> local_q_, global_m_;
    float root_off_[3] = {0, 0, 0};
    float scale_ = 1.0f, flap_hz_ = 2.4f;
    float w_[kPoses] = {1, 0, 0, 0, 0, 0};
    float clock_ = 0.0f, flap_ = 0.0f, pose_t_ = 0.0f;
    int pose_ = kPerch;
    float jaw_now_ = 0.0f, talk_t_ = 0.0f;
    float head_yaw_now_ = 0.0f, head_yaw_to_ = 0.0f, look_next_ = 1.5f;
    float pelvis_y_ = 0.4f;
    float chord_s_ = 1.0f;   // this frame's Params::chord
};

}  // namespace engine

#endif
