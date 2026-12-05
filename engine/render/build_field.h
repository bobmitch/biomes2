#pragma once
// ---------------------------------------------------------------------------
// THE CPU'S OWN CASTS AGAINST WHAT THE PLAYER HAS BUILT.
//
// This WAS a volume (ADR-009 phase 3's second attempt, then ADR-010): 64 x
// 32 x 64 cells of 1 m round the camera plus a 0.5 m level inside it, filled
// from the pieces' oriented boxes and read by every lit shader with one
// trilinear fetch. ADR-011 phase 4 deleted all of that, and ADR-012 moved the
// surfaces' own light onto the surfaces. What is left is the half no shader
// can do for itself:
//   * the CPU's own evaluation of build_gi.h's arithmetic at a POINT, for
//     the air at the camera (the mist and the haze are lit by the share of
//     open sky AT THE EYE, which no fetch of a field over surfaces gives),
//     for a BODY indoors, and for what --build-test and --leak-test assert;
//   * the EMITTERS near the camera, which a body is lit by analytically.
//
// IT TRAVERSES THE SAME TREE THE BAKE DOES (engine/build/build_bvh.h), so
// the two agree about what a ray hits by construction -- they were two
// independent walks over two differently gathered box lists before, and the
// CPU's was capped at BG_BOXES with a 20 m radius round the camera.
//
// The arithmetic itself, and the whole argument for it, is in build_gi.h,
// which still compiles as C++ and as HLSL for exactly this reason.
// Presentation only; nothing here is upstream of the golden hash.
// ---------------------------------------------------------------------------
#include "engine/render/build_gi.h"

#include <cstdint>
#include <string>
#include <vector>

namespace engine {

namespace build {
class Structures;
class BuildBvh;
}

class BuildField {
public:
    // How far from the camera a piece counts as NEAR. Nothing is capped by
    // it any more -- the tree holds every box in the world and a ray's own
    // reach (kBgReach) is what bounds a cast -- so this only decides what
    // the shot report calls near and which emitters a body is lit by.
    static constexpr float kGather = 20.0f;

    // This frame's tree and the emitters in it. Returns how many boxes are
    // within kGather; 0 means nothing is built near enough to matter.
    size_t gather(const build::Structures* structures, const float cam[3], unsigned long long frame);
    size_t boxes() const { return boxes_; }
    // How many of those boxes give light off (ADR-010 decision 7).
    size_t emitters() const { return emits_; }
    // How many were in range before any cap. Since the BVH nothing caps
    // this list, so the two are equal and `capped` is the tree's own
    // overflow -- which is counted, never silent (ADR-010 decision 12).
    size_t boxes_total() const { return boxes_total_; }
    bool capped() const { return overflow_ > 0; }

    // A piece was placed, removed or damaged, or a save was loaded: the
    // camera's accumulated enclosure starts over.
    void invalidate() { settle_ = 0; cam_valid_ = false; }

    // WHAT A CELL WOULD HOLD at an exact point: the share of the outside
    // still open and which way it is, before any floor, normal or gain.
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
    // THE EMISSIVE ANSWER AT AN EXACT POINT, in lux. With no normal it is
    // the directionless answer, which is what the AIR in a room wants; with
    // one it is the stored direction's own weight. `exact` instead weights
    // every ray by its cosine, which is the honest answer a payload can
    // only approach -- --leak-test compares the two, so what the direction
    // is worth is a number and not an opinion.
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
    // ONE EMITTER, COPIED rather than indexed. The tree is rebuilt whenever
    // a piece moves and an index into its box list would then mean a
    // different box; the geometry a lamp needs is seven floats, and the
    // visibility ray traverses whatever tree is current.
    struct Em {
        float c[3];
        float cs, sn, cp, sp;
        float h[3];
        float em[3];
    };
    // Out of any piece that holds the point, as the shader does.
    void escape(float q[3]) const;

    const build::BuildBvh* bvh_ = nullptr;
    float turn_[2] = {1.0f, 0.0f};
    unsigned settle_ = 0;
    size_t boxes_ = 0, boxes_total_ = 0, emits_ = 0, overflow_ = 0;
    float cam_enc_ = 1.0f;
    bool cam_valid_ = false;
    std::vector<Em> em_;
    mutable std::vector<uint32_t> hits_;   // scratch for the point query
};

}  // namespace engine
