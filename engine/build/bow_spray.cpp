#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/build/bow_spray.h"

#include <algorithm>
#include <cmath>

namespace engine {
namespace build {

namespace {

// A stretch of the bow in model space (+x port, +z the bow), port side: the
// station's skin as a function of height.
struct Stretch {
    float z = 0.0f, half = 0.0f;     // its middle and half its length
    float x_rest = 0.0f;             // the skin at the waterline she floats at
    float keel = 0.0f, rail = 0.0f;  // the hull's bottom and top there, model y
    bool  across = false;            // a raft's: laid ACROSS the front, z is its x
};

// The skin's half breadth at height y of a ship's station.
float skin_x(const HolkasLines& H, float z, float y) {
    const float s = std::max(-1.0f, std::min(1.0f, H.s_of(z)));
    const float k = H.keel(s), h = H.sheer(s);
    return H.half_breadth(s) * H.shape(s, (y + k) / std::max(0.05f, h + k));
}

float smooth(float t) {
    t = std::max(0.0f, std::min(1.0f, t));
    return t * t * (3.0f - 2.0f * t);
}

}  // namespace

void BowSpray::step(const Rafts& rafts, const WaterFn& water, const float eye[3], float reach, float dt) {
    jets_.clear();
    ++tick_;
    if (!water || dt <= 1e-5f) return;
    for (const Raft& r : rafts.list()) {
        if (r.sinking) continue;
        const float dx = r.pos[0] - eye[0], dz = r.pos[2] - eye[2];
        if (dx * dx + dz * dz > reach * reach) continue;
        const PieceDef& d = rafts.def(r);
        const VesselDef& V = d.vessel;
        const bool ship = V.form == VesselForm::Holkas;
        const HolkasLines H(d.w, d.h);
        State& st = state_[r.id];
        // Seen again after a gap (she was out of reach): the difference
        // against a stale height would be a slam out of nowhere.
        if (st.seen + 1 != tick_) st.fresh = true;
        st.seen = tick_;

        const float fwd[3] = {std::sin(r.yaw), 0.0f, std::cos(r.yaw)};
        const float port[3] = {std::cos(r.yaw), 0.0f, -std::sin(r.yaw)};
        const float way = r.vel[0] * fwd[0] + r.vel[1] * fwd[2];

        for (int i = 0; i < kStretches; ++i) {
            Stretch s;
            if (ship) {
                // From a third of the way forward of amidships to the stem.
                const float z0 = 0.30f * H.z_bow, z1 = 0.97f * H.z_bow;
                const float len = (z1 - z0) / float(kStretches);
                s.z = z0 + (float(i) + 0.5f) * len;
                s.half = 0.5f * len;
                const float q = H.s_of(s.z);
                s.keel = -H.keel(q);
                s.rail = H.sheer(q);
                s.x_rest = skin_x(H, s.z, 0.0f);
            } else {
                // A RAFT meets the water with its log ends, square: the
                // stretches lie across its front, half to a side.
                const float len = 0.5f * d.w / float(kStretches);
                s.across = true;
                s.x_rest = (float(i) + 0.5f) * len;
                s.z = 0.5f * d.h;
                s.half = 0.5f * len;
                s.keel = -V.draft_m;
                s.rail = 0.5f * d.thickness + 0.1f;
            }
            for (int si = 0; si < 2; ++si) {
                const float sg = si == 0 ? 1.0f : -1.0f;
                Side& w = st.s[si][i];
                // How high the water stands on the hull here, in her own
                // frame: at a POINT OF THE HULL, so its rate of change is
                // the wave, her plunge and her way together.
                const float m0[3] = {sg * s.x_rest, 0.0f, s.z};
                float p0[3];
                rafts.to_world(r, m0, p0);
                const float h = water(p0[0], p0[2]) - p0[1];
                if (st.fresh) { w.h = h; w.rise = 0.0f; }
                const float raw = (h - w.h) / dt;
                w.h = h;
                w.rise += (raw - w.rise) * (1.0f - std::exp(-dt / tuning.smooth_s));

                BowJet j;
                j.id = r.id;
                j.side = si == 0 ? 1 : -1;
                j.stretch = i;
                j.len = 2.0f * s.half;
                j.rise = w.rise;
                // Clear of the water: nothing to throw.
                if (h < s.keel + 0.02f) continue;
                const float y = std::min(h, s.rail);
                // The skin there: how fast it flares outward going up, and
                // how fast it narrows going forward.
                float x = s.x_rest, flare, narrow;
                if (ship) {
                    x = skin_x(H, s.z, y);
                    const float e = 0.06f;
                    flare = (skin_x(H, s.z, std::min(y + e, s.rail)) - skin_x(H, s.z, y - e)) /
                            (std::min(y + e, s.rail) - (y - e));
                    narrow = -(skin_x(H, std::min(s.z + 0.1f, H.z_bow), y) - skin_x(H, s.z - 0.1f, y)) /
                             (std::min(s.z + 0.1f, H.z_bow) - (s.z - 0.1f));
                    flare = std::max(0.0f, std::min(flare, 2.0f));
                    narrow = std::max(0.0f, std::min(narrow, 2.0f));
                } else {
                    // Round log ends: struck square from ahead, and scooping.
                    flare = 0.45f;
                    narrow = 0.55f;
                }
                const float nl = 1.0f / std::sqrt(1.0f + flare * flare + narrow * narrow);
                const float up = std::max(0.0f, w.rise);
                j.impact = std::max(0.0f, (std::max(0.0f, way) * narrow + up * flare) * nl);
                j.power = up * j.impact;
                // Over the rail the sea is coming aboard, not being thrown.
                if (h > s.rail + 0.8f) j.power *= 0.35f;
                const float t = (j.power - tuning.power_lo) / std::max(0.1f, tuning.power_hi - tuning.power_lo);
                j.strength = t <= 0.0f ? 0.0f : std::min(kMaxStrength, t) * V.bow_spray;
                if (t <= 0.0f) j.power = 0.0f;
                // ... and what she turns at the stem just by going: only the
                // two foremost stretches, and by her way alone.
                if (i >= kStretches - 2 || s.across) j.cut = std::max(0.0f, way) * narrow * nl * V.bow_spray;

                const float m1[3] = {sg * (x + 0.06f), y, s.z};
                rafts.to_world(r, m1, j.at);
                for (int k = 0; k < 3; ++k) {
                    j.out[k] = s.across ? fwd[k] * 0.8f + port[k] * sg * 0.6f * (s.x_rest / (0.5f * d.w)) : port[k] * sg;
                    j.along[k] = (s.across ? port[k] : fwd[k]) * s.half;
                }
                const float ol = std::sqrt(j.out[0] * j.out[0] + j.out[2] * j.out[2]);
                j.out[0] /= std::max(ol, 1e-4f);
                j.out[2] /= std::max(ol, 1e-4f);
                // UP THE SKIN AND OFF THE FLARE: steep at the stem, where the
                // sides are near vertical and the two sheets rise as a crest
                // over the bow, laid further out down her shoulders; a hard
                // slam goes higher. A little of her way is in it.
                const float f = float(i) / float(kStretches - 1);
                const float o = 0.85f + 0.35f * flare - 0.25f * f;
                const float u = 0.95f + 0.45f * f + 0.25f * smooth(j.strength);
                const float a = 0.18f + 0.12f * f;
                float l = 0.0f;
                for (int k = 0; k < 3; ++k) {
                    j.dir[k] = j.out[k] * o + fwd[k] * a + (k == 1 ? u : 0.0f);
                    l += j.dir[k] * j.dir[k];
                }
                l = std::sqrt(l);
                for (int k = 0; k < 3; ++k) j.dir[k] /= l;
                j.hull[0] = r.vel[0];
                j.hull[1] = r.vy - r.pitch_rate * s.z;   // bow down is a positive pitch
                j.hull[2] = r.vel[1];
                {
                    const float drag = 0.30f;
                    const float push = (1.0f - drag) * std::max(0.0f, way) * (s.across ? 0.9f : narrow) + 0.3f;
                    for (int k = 0; k < 3; ++k)
                        j.carry[k] = k == 1 ? 0.0f : drag * j.hull[k] + j.out[k] * push;
                }
                j.speed = std::min(tuning.jet_max, tuning.jet_base + tuning.jet_impact * j.impact + 0.45f * up);
                if (j.strength > 0.0f || j.cut > 0.2f) jets_.push_back(j);
            }
        }
        st.fresh = false;
    }
    // Forget the ones that are gone.
    if ((tick_ & 255u) == 0u)
        for (auto it = state_.begin(); it != state_.end();) {
            if (tick_ - it->second.seen > 1024u) it = state_.erase(it);
            else ++it;
        }
}

}  // namespace build
}  // namespace engine
