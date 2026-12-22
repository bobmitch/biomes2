// ---------------------------------------------------------------------------
// THE WATER A BOW THROWS (bow flare): when, where and how hard.
//
// A bow driven down into a wave drives its FLARED skin at the water, and the
// water it displaces has nowhere to go but up along that skin: a sheet off
// each side, thrown outward by the flare. Not a simulation of it -- the
// MOMENT and the STRENGTH are physical, and the look is particles'
// (particles.json bow_sheet, bow_mist, bow_drop; main.cpp's bow_frame).
//
// The forward part of the hull is cut into stretches a side. Each frame, for
// each, against the water the hull is running into (her own wake left out):
//   rise    how fast the water climbs the hull there, m/s: the wave's own
//           motion, the bow's plunge, and her way carrying her into the
//           wave's face, all in one difference taken at a point of the hull;
//   impact  the speed the skin and the water close at, ALONG THE SKIN'S OWN
//           NORMAL: her way times the plan's narrowing, plus the rise times
//           the flare. A wall-sided stretch barely slaps, a flared one does;
//   power   rise x impact: what is displaced a second, times how hard. This
//           is what the spray is thrown by, so a gentle swell throws nothing
//           and a slam at speed throws everything, with no timer anywhere.
// Water is thrown only while it is RISING on the hull: a bow lifting out
// throws nothing, and one clear of the water throws nothing until it lands.
// Beside it, a hull under way always turns a little water at her stem
// (`cut`), slam or none.
//
// No renderer and no particles here, so --ship-test can assert on it.
// ---------------------------------------------------------------------------
#ifndef ENGINE_BUILD_BOW_SPRAY_H
#define ENGINE_BUILD_BOW_SPRAY_H

#include "engine/build/raft.h"

#include <functional>
#include <unordered_map>
#include <vector>

namespace engine {
namespace build {

// One stretch of one side of a bow, this frame, in the world.
struct BowJet {
    uint32_t id = 0;
    int   side = 0;                    // +1 model +x (port), -1 starboard
    int   stretch = 0;                 // 0 the aftmost
    float at[3] = {0, 0, 0};           // where the water meets the skin
    float along[3] = {0, 0, 0};        // half the stretch, along the hull
    float out[3] = {0, 0, 0};          // away from the hull, level
    float dir[3] = {0, 1, 0};          // the way the sheet leaves (unit)
    float hull[3] = {0, 0, 0};         // the hull's own velocity there
    // The water's velocity as it leaves the skin, before it is thrown: a
    // little of her way, and the skin's own OUTWARD push -- a bow narrowing
    // forward shoulders the water aside at her way times that narrowing. Left
    // out, she sails over her own spray and it is seen inside her.
    float carry[3] = {0, 0, 0};
    float len = 0.0f;                  // the stretch, metres
    float rise = 0.0f, impact = 0.0f;  // m/s (above)
    float power = 0.0f;                // m^2/s^2; 0 while nothing is thrown
    float strength = 0.0f;             // power over Tuning's range, 0..kMaxStrength
    float cut = 0.0f;                  // m/s: her way into the water at the stem
    float speed = 0.0f;                // the sheet's, m/s
};

class BowSpray {
public:
    static const int kStretches = 5;
    static constexpr float kMaxStrength = 1.5f;
    struct Tuning {
        // The power a sheet begins at and the one that throws a whole one.
        float power_lo = 1.2f, power_hi = 12.0f;
        float jet_base = 1.8f, jet_impact = 1.6f, jet_max = 11.0f;   // the sheet's speed
        float smooth_s = 0.05f;   // the rise is eased over this
    };
    Tuning tuning;

    using WaterFn = Rafts::WaterFn;
    // A frame. `water` is the surface she runs into, without her own wake.
    // Vessels further than `reach` from `eye` are passed over.
    void step(const Rafts& rafts, const WaterFn& water, const float eye[3], float reach, float dt);
    const std::vector<BowJet>& jets() const { return jets_; }
    void clear() { state_.clear(); jets_.clear(); }

private:
    struct Side { float h = 0.0f, rise = 0.0f; };
    struct State { Side s[2][kStretches]; bool fresh = true; unsigned seen = 0; };
    std::unordered_map<uint32_t, State> state_;
    std::vector<BowJet> jets_;
    unsigned tick_ = 0;
};

}  // namespace build
}  // namespace engine

#endif
