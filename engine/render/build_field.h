#pragma once
// ---------------------------------------------------------------------------
// THE BUILDING'S BOXES, and the CPU's own evaluation of what they leave open.
//
// This WAS a volume (ADR-009 phase 3's second attempt, then ADR-010): 64 x
// 32 x 64 cells of 1 m round the camera plus a 0.5 m level inside it, filled
// from the pieces' oriented boxes and read by every lit shader with one
// trilinear fetch. ADR-011 phase 4 deleted all of that. The near field's
// probes trace the same boxes now -- they were already marching the terrain
// through the same cells -- so a second volume, a second accumulation and a
// second reader were describing the same geometry twice.
//
// What is left is the half the GPU could never do for itself:
//   * the GATHER -- which pieces are near enough to matter, their oriented
//     boxes, their emission, and whether the BG_BOXES cap bound (a silent
//     cap in this layer has been wrong three times out of three);
//   * the CPU's own evaluation of build_gi.h's arithmetic at a POINT, for
//     the air at the camera (the mist and the haze are lit by the share of
//     open sky AT THE EYE, which no fetch of a field over surfaces gives)
//     and for what --build-test and --leak-test assert.
//
// The arithmetic itself, and the whole argument for it, is in build_gi.h,
// which still compiles as C++ and as HLSL for exactly this reason.
// Presentation only; nothing here is upstream of the golden hash.
// ---------------------------------------------------------------------------
#include "engine/render/build_gi.h"

#include <string>
#include <vector>

namespace engine {

namespace build {
class Structures;
}

class BuildField {
public:
    // How far from the camera a piece is worth carrying. Shorter than the
    // volume's half extent (32 m), so its edge cells are always open and the
    // trilinear fetch has nothing to fall off.
    static constexpr float kGather = 20.0f;

    // This frame's boxes, from the piece map. Returns how many were taken; 0
    // means nothing is built near enough to matter and `record` does nothing.
    size_t gather(const build::Structures* structures, const float cam[3], unsigned long long frame);
    size_t boxes() const { return boxes_; }
    // THE LIST THE NEAR FIELD TRACES (ADR-011 phase 4), four float4 a box:
    // centre and cos(yaw), half extents and sin(yaw), the pitch a roof has,
    // and what the box gives off in linear nits. Always BG_BOXES long;
    // `boxes()` says how many are real.
    const float* piece_data() const { return piece_.empty() ? nullptr : piece_.data(); }
    // How many of those boxes give light off (ADR-010 decision 7). 0 means
    // the emissive volume is not read at all: the renderer hands the
    // shaders a gain of 0 rather than clearing a volume nobody looks at.
    size_t emitters() const { return emits_; }
    // How many pieces were in range before BG_BOXES cut the list. Greater
    // than boxes() means the cap bound and a piece in reach is not in the
    // field at all (ADR-010 decision 12); the shot report prints both.
    size_t boxes_total() const { return boxes_total_; }
    bool capped() const { return boxes_total_ > boxes_; }
    // ONE SPHERE ROUND EVERYTHING GATHERED, widened by `pad`: (centre, r).
    // r is 0 when nothing is built, which is the whole of what the lit
    // shaders need to know before they ask the near field anything.
    void bound(float out[4], float pad) const;

    // A piece was placed, removed or damaged, or a save was loaded: the
    // camera's accumulated enclosure starts over.
    void invalidate() { settle_ = 0; prev_valid_ = false; cam_valid_ = false; }

    // The same scalar the shader reads, evaluated exactly at a point -- the
    // renderer uses it at the camera, for the AIR there, which no fetch of a
    // field over surfaces can give. `floor_` is what a sealed room keeps.
    // WHAT A CELL WOULD HOLD at an exact point: the share of the outside
    // still open and which way it is, before any floor, normal or gain.
    // The volume is this sampled on a grid, so the two compared is exactly
    // what the lattice costs -- which is the question phase 4 asks.
    void raw_at(const float p[3], float out[4]) const;
    // The same with the ray set turned by a given angle, so one point can
    // be averaged over several rotations (camera_enclosure).
    void raw_at_turn(const float p[3], float out[4], float tc, float ts) const;
    // ROTATIONS AVERAGED AT THE CAMERA. 32 rays quantise the open share to
    // 1/32, and at the camera that lands on the WHOLE FRAME through the
    // haze and the mist -- see camera_enclosure.
    static const int kCamTurns = 24;
    // `n` is the surface's own normal and `dir` the gain on it (ADR-010
    // decision 3); a null normal is the DIRECTIONLESS answer, which is what
    // the AIR at the camera wants -- a point in the middle of a room faces
    // no way at all.
    float enclosure_at(const float p[3], float floor_, const float n[3] = nullptr,
                       float dir = 0.0f) const;
    // THE EMISSIVE ANSWER AT AN EXACT POINT, linear nits of mean radiance
    // over the ray set -- what a cell of the second volume holds. With a
    // normal it is the cosine-weighted answer instead, which is what a
    // directional payload would give and what the volume deliberately does
    // not store; `--build-test` section 24 compares the two, so the choice
    // has a number behind it.
    // THE EMISSIVE ANSWER AT AN EXACT POINT, in lux: what the volume
    // holds, read the way the shader reads it. With no normal it is the
    // directionless answer, which is what the AIR in a room wants; with
    // one it is the stored direction's own weight. `exact` instead
    // weights every ray by its cosine, which is the honest answer a
    // payload can only approach -- `--leak-test` compares the two, so
    // what the direction is worth is a number and not an opinion.
    void emit_at(const float p[3], float out[3], const float n[3] = nullptr,
                 bool exact = false) const;
    // The same with the ray set turned by a given angle.
    void emit_at_turn(const float p[3], float out[3], const float n[3], bool exact, float tc,
                      float ts) const;
    // WHAT A BODY STANDING AT `p` IS LIT BY INDOORS: the directionless
    // share of the outside it sees (`open`, through the floor; `turns`
    // FIXED turns of the ray set, so it does not flicker), and the lamps'
    // irradiance on a surface facing them (`emit`, lux) from the direction
    // `dir`, analytic. A body has no lightmap, so this is what the
    // character shader multiplies its sky and bounce by -- without it a
    // player in a sealed room is lit as if standing in a meadow, against an
    // eye held seven stops under the open sky. 1 and 0 with nothing built.
    void body_light(const float p[3], int turns, float floor_, float& open, float emit[3],
                    float dir[3]) const;
    // The camera's, ACCUMULATED. One point and thirty-two rays has the same
    // variance the volume had, and it drives the haze and the mist in the
    // room, so without this the air pulses while the surfaces hold still.
    // It lags a few frames, which only the haze sees.
    float camera_enclosure(const float p[3], float floor_);

private:
    struct Constants {
        float origin[4];   // min corner xyz, metres a cell
        float prev[4];     // last frame's min corner xyz, 1 if the history is usable
        float turn[4];     // cos, sin, boxes, the blend
        float misc[4];     // the largest half extent of any box, then the volume's shape
        float step[4];     // this frame's phase, the stride, how many emitters
        float box[3 * BG_BOXES][4];
        // THE EMITTERS, as (linear nits rgb, which box). Their geometry is
        // never carried twice -- an emissive piece is an ordinary box in
        // the list above, because it occludes like any other and because
        // the emissive pass has to know it is the NEAREST box along a ray
        // before it counts.
        float em[BG_EMITS][4];
    };
    int nx_ = BG_FX, ny_ = BG_FY, nz_ = BG_FZ;
    float cell_ = kBgCell;
    int stride_ = 1;
    float origin_[3] = {}, prev_origin_[3] = {}, turn_[2] = {1.0f, 0.0f};
    bool prev_valid_ = false;
    unsigned settle_ = 0;
    size_t boxes_ = 0, boxes_total_ = 0, emits_ = 0;
    float cam_enc_ = 1.0f;
    bool cam_valid_ = false;
    Constants c_ = {};
    std::vector<float> piece_;
};

}  // namespace engine
