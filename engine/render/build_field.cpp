#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/render/build_field.h"
#include "engine/build/build_bvh.h"
#include "engine/build/structures.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace engine {

constexpr float BuildField::kGather;

size_t BuildField::gather(const build::Structures* structures, const float cam[3],
                          unsigned long long frame) {
    const size_t was = boxes_;
    boxes_ = 0;
    boxes_total_ = 0;
    emits_ = 0;
    overflow_ = 0;
    em_.clear();
    bvh_ = nullptr;
    if (!structures) {
        // Nothing near. There is no volume any more (docs/adr-012): what
        // is left of this class is the CPU evaluators -- the enclosure at
        // the CAMERA, for the air and the exposure hold, and the points
        // --leak-test and --build-test meter. Whatever the gather still
        // holds is another place's, so do not blend into it.
        settle_ = 0;
        cam_valid_ = false;
        return 0;
    }
    const build::BuildBvh& bvh = structures->gi_bvh();
    overflow_ = bvh.overflow();
    hits_.clear();
    bvh.in_sphere(cam, kGather, hits_);
    boxes_ = hits_.size();
    boxes_total_ = boxes_;
    if (boxes_ == 0) {
        settle_ = 0;
        cam_valid_ = false;
        return 0;
    }
    bvh_ = &bvh;
    if (was == 0) invalidate();   // the first frame near a building
    // The ray set's turn, a low-discrepancy sequence across frames: with a
    // FIXED set a room's brightness would step as the hut is turned and a
    // doorway would be worth one ray or two depending which way it faced,
    // and with a fresh RANDOM one the answer crawls (build_gi.h has the
    // measurement). R1 spreads successive turns as far apart as a sequence
    // can, which is what an accumulator wants.
    const float t = bg_turn_at(unsigned(frame));
    turn_[0] = std::cos(t);
    turn_[1] = std::sin(t);
    // WHICH OF THEM GIVE LIGHT OFF (ADR-010 decision 7), copied out: the
    // tree is rebuilt whenever a piece moves, so an index into its box
    // list would mean a different box the moment anything is placed.
    // Past BG_EMITS the rest are left out, as before.
    const std::vector<build::Structures::Box>& bx = bvh.boxes();
    for (size_t k = 0; k < hits_.size() && em_.size() < size_t(BG_EMITS); ++k) {
        const build::Structures::Box& b = bx[hits_[k]];
        if (b.em[0] <= 0.0f && b.em[1] <= 0.0f && b.em[2] <= 0.0f) continue;
        Em e;
        for (int m = 0; m < 3; ++m) { e.c[m] = b.c[m]; e.h[m] = b.h[m]; e.em[m] = b.em[m]; }
        e.cs = b.cs;
        e.sn = b.sn;
        e.cp = b.cp;
        e.sp = b.sn_p;
        em_.push_back(e);
    }
    emits_ = em_.size();
    return boxes_;
}

// OUT OF ANY PIECE THAT HOLDS THE POINT: the first one, and then again,
// since pieces overlap on purpose and the escaped point can land inside the
// next (BG_ESCAPE_PASSES, build_gi.h). A POINT QUERY over the tree, where
// it used to be a sweep over the gathered list.
void BuildField::escape(float q[3]) const {
    if (!bvh_) return;
    for (int pass = 0; pass < BG_ESCAPE_PASSES; ++pass) {
        hits_.clear();
        bvh_->at_point(q, hits_);
        if (hits_.empty()) break;
        const std::vector<build::Structures::Box>& bx = bvh_->boxes();
        bool moved = false;
        for (size_t k = 0; k < hits_.size() && !moved; ++k) {
            const build::Structures::Box& b = bx[hits_[k]];
            float ex = 0.0f, ey = 0.0f, ez = 0.0f;
            if (bg_escape_box(q[0] - b.c[0], q[1] - b.c[1], q[2] - b.c[2], b.cs, b.sn, b.cp,
                              b.sn_p, b.h[0], b.h[1], b.h[2], ex, ey, ez)) {
                q[0] += ex;
                q[1] += ey;
                q[2] += ez;
                moved = true;
            }
        }
        if (!moved) break;
    }
}

void BuildField::raw_at(const float p[3], float out[4]) const {
    raw_at_turn(p, out, turn_[0], turn_[1]);
}

void BuildField::raw_at_turn(const float p[3], float out[4], float tc, float ts) const {
    out[0] = 1.0f;
    out[1] = out[2] = out[3] = 0.0f;
    if (!bvh_ || boxes_ == 0) return;
    float q[3] = {p[0], p[1], p[2]};
    escape(q);
    // A RAY AT A TIME THROUGH THE TREE, where it was every gathered box
    // against every ray not already blocked. The per-box test is the same
    // one (`bg_ray_t` inside BuildBvh::occluded), so the mask is the same
    // mask: only the search for which boxes to test has changed.
    unsigned mask = 0u;
    for (int j = 0; j < BG_RAYS; ++j) {
        float w[3];
        bg_ray_world(j, tc, ts, w[0], w[1], w[2]);
        if (bvh_->occluded(q, w, kBgReach)) mask |= 1u << j;
    }
    out[0] = bg_open(mask);
    bg_escape_dir(mask, tc, ts, out[1], out[2], out[3]);
}

// THE EMISSIVE ANSWER AT AN EXACT POINT (ADR-010 decision 7), in lux.
// With `n` it is the cosine-weighted answer -- the irradiance a surface
// facing that way really takes -- which is what a directional payload would
// store and what the volume deliberately did not; without it, the mean
// radiance times kPi, which is what the volume did store.
void BuildField::emit_at(const float p[3], float out[3], const float n[3], bool exact) const {
    emit_at_turn(p, out, n, exact, turn_[0], turn_[1]);
}

void BuildField::body_light(const float p[3], int turns, float floor_, float& open, float emit[3],
                            float dir[3]) const {
    open = 1.0f;
    for (int k = 0; k < 3; ++k) emit[k] = dir[k] = 0.0f;
    dir[1] = 1.0f;
    if (!bvh_ || boxes_ == 0) return;
    // THE SAME RAY SET EVERY FRAME, NOT THE FRAME'S TURN. The camera's
    // enclosure turns the set each frame and averages the noise away over
    // frames; a body would show that noise as a flicker, and with `turns`
    // evenly spread round a re-rolled turn it RESONATES -- swept on a
    // player's room, the body's frame-to-frame change was 2.9 levels at one
    // turn, 19.1 at eight and 5.8 at twenty-four, against 0.31 on the wall
    // beside it. Fixed, the share is a pure function of where the body
    // stands: still when it stands still, and stepping in 1 / (32 turns)
    // when it walks, which at eight turns is 0.4% of the sky. Its error is a
    // BIAS rather than noise, which on one scalar for a whole body is
    // nothing anyone can see.
    float f[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    for (int t = 0; t < turns; ++t) {
        const float ang = float(t) * (6.28318531f / float(turns));
        float g[4];
        raw_at_turn(p, g, std::cos(ang), std::sin(ang));
        for (int k = 0; k < 4; ++k) f[k] += g[k];
    }
    const float inv = 1.0f / float(turns);
    for (int k = 0; k < 4; ++k) f[k] *= inv;
    open = bg_enclosure_at(f[0], f[1], f[2], f[3], 0.0f, 0.0f, 0.0f, 0.0f, floor_);
    if (emits_ == 0) return;
    // THE LAMPS ANALYTICALLY, NOT BY `emit_at`, for dark vision's reason: a
    // 1 m panel across a room is under one ray in thirty-two, so the ray
    // estimate read 0.7 / 2.1 / 3.1 lux at eight turns, 0.7 / 1.0 / 1.2 at
    // twenty-four and 0 on another frame -- a body popping as it walks. A
    // flat emitter of radiance L and area A puts L A cos / d2 on a point
    // facing it, and the one visibility ray is the tree's own nearest-hit
    // test, so a wall between the two blocks it exactly and nothing needs
    // physics. Returned as the irradiance FACING the lamps and the
    // direction they are in, so the side of a body turned to a lamp is lit
    // and the side turned away is not.
    float q[3] = {p[0], p[1], p[2]};
    escape(q);
    float wdir[3] = {0.0f, 0.0f, 0.0f};
    for (size_t k = 0; k < em_.size(); ++k) {
        const Em& e = em_[k];
        float w[3] = {e.c[0] - q[0], e.c[1] - q[1], e.c[2] - q[2]};
        const float d2 = w[0] * w[0] + w[1] * w[1] + w[2] * w[2];
        if (d2 > kBgReach * kBgReach || d2 < 1e-6f) continue;
        const float d = std::sqrt(d2);
        for (int m = 0; m < 3; ++m) w[m] /= d;
        // The face it gives light off is its biggest, whose normal is the
        // box's thinnest axis: x is (cs, 0, sn), z is (-sn, 0, cs), y is up
        // (only a roof pitches, and nothing pitched emits).
        const float cs = e.cs, sn = e.sn;
        float nrm[3], area;
        if (e.h[0] <= e.h[1] && e.h[0] <= e.h[2]) { nrm[0] = cs; nrm[1] = 0.0f; nrm[2] = sn; area = 4.0f * e.h[1] * e.h[2]; }
        else if (e.h[1] <= e.h[2]) { nrm[0] = 0.0f; nrm[1] = 1.0f; nrm[2] = 0.0f; area = 4.0f * e.h[0] * e.h[2]; }
        else { nrm[0] = -sn; nrm[1] = 0.0f; nrm[2] = cs; area = 4.0f * e.h[0] * e.h[1]; }
        const float ce = std::fabs(nrm[0] * w[0] + nrm[1] * w[1] + nrm[2] * w[2]);
        if (ce <= 0.0f) continue;
        // Visible: the emitter's own box is entered at `te`, so anything
        // entered strictly before it is in the way. Its own box is not,
        // which is why nothing has to be skipped by index.
        float ox, oy, oz, dx, dy, dz;
        bg_box_point(q[0] - e.c[0], q[1] - e.c[1], q[2] - e.c[2], e.cs, e.sn, e.cp, e.sp,
                     ox, oy, oz);
        bg_dir_in_box(w[0], w[1], w[2], e.cs, e.sn, e.cp, e.sp, dx, dy, dz);
        const float te = bg_ray_t(ox, oy, oz, dx, dy, dz, e.h[0], e.h[1], e.h[2]);
        if (te >= kBgFar) continue;
        if (bvh_->occluded(q, w, te - kBgAhead)) continue;
        const float g = area * ce / (std::max)(d2, 0.25f);
        float lum = 0.0f;
        for (int m = 0; m < 3; ++m) {
            emit[m] += e.em[m] * g;
            lum += e.em[m] * g * (m == 0 ? 0.2126f : m == 1 ? 0.7152f : 0.0722f);
        }
        for (int m = 0; m < 3; ++m) wdir[m] += lum * w[m];
    }
    const float wl = std::sqrt(wdir[0] * wdir[0] + wdir[1] * wdir[1] + wdir[2] * wdir[2]);
    if (wl > 1e-8f)
        for (int m = 0; m < 3; ++m) dir[m] = wdir[m] / wl;
}

void BuildField::emit_at_turn(const float p[3], float out[3], const float n[3], bool exact,
                              float tc, float ts) const {
    out[0] = out[1] = out[2] = 0.0f;
    if (!bvh_ || boxes_ == 0 || emits_ == 0) return;
    float q[3] = {p[0], p[1], p[2]};
    escape(q);
    // The NEAREST emitter along each ray, then everything else in front
    // of it. A lamp behind a wall lights nothing and a lamp in front of
    // one lights everything, and only the distance tells the two apart.
    float te[BG_RAYS];
    int ei[BG_RAYS];
    for (int j = 0; j < BG_RAYS; ++j) { te[j] = kBgFar; ei[j] = -1; }
    for (size_t k = 0; k < em_.size(); ++k) {
        const Em& e = em_[k];
        const float dw[3] = {q[0] - e.c[0], q[1] - e.c[1], q[2] - e.c[2]};
        if (!bg_box_in_reach(dw[0], dw[1], dw[2], e.h[0], e.h[1], e.h[2])) continue;
        float ox, oy, oz;
        bg_box_point(dw[0], dw[1], dw[2], e.cs, e.sn, e.cp, e.sp, ox, oy, oz);
        for (int j = 0; j < BG_RAYS; ++j) {
            float dx, dy, dz;
            bg_box_sray(j, tc, ts, e.cs, e.sn, e.cp, e.sp, dx, dy, dz);
            const float t = bg_ray_t(ox, oy, oz, dx, dy, dz, e.h[0], e.h[1], e.h[2]);
            if (t < te[j]) { te[j] = t; ei[j] = int(k); }
        }
    }
    // ANYTHING IN FRONT OF IT, through the tree: one occlusion query a ray
    // where this used to be every gathered box against every ray.
    for (int j = 0; j < BG_RAYS; ++j) {
        if (ei[j] < 0) continue;
        float w[3];
        bg_sphere_world(j, tc, ts, w[0], w[1], w[2]);
        if (bvh_->occluded(q, w, te[j] - kBgAhead)) ei[j] = -1;
    }
    // What the cell would hold: the mean radiance, and the mean
    // direction the light came from, weighted by its luminance.
    float mean[3] = {0.0f, 0.0f, 0.0f}, dir[3] = {0.0f, 0.0f, 0.0f}, lum = 0.0f;
    for (int j = 0; j < BG_RAYS; ++j) {
        if (ei[j] < 0) continue;
        const float* e = em_[size_t(ei[j])].em;
        // The ray in the WORLD, which is the set's own turn and nothing
        // else: the frames above are each box's own.
        float wx, wy, wz;
        bg_sphere_world(j, tc, ts, wx, wy, wz);
        if (exact) {
            const float c0 = n ? n[0] * wx + n[1] * wy + n[2] * wz : 1.0f;
            if (c0 > 0.0f)
                for (int k = 0; k < 3; ++k) out[k] += c0 * kBgRaySr * e[k];
            continue;
        }
        const float l = 0.2126f * e[0] + 0.7152f * e[1] + 0.0722f * e[2];
        lum += l;
        dir[0] += l * wx; dir[1] += l * wy; dir[2] += l * wz;
        for (int k = 0; k < 3; ++k) mean[k] += kBgEmitMean * e[k];
    }
    if (exact) return;
    if (lum > 0.0f)
        for (int k = 0; k < 3; ++k) dir[k] /= lum;
    const float w = n ? bg_emit_weight(dir[0], dir[1], dir[2], n[0], n[1], n[2])
                      : bg_emit_scale(1.0f);
    for (int k = 0; k < 3; ++k) out[k] = mean[k] * w;
}

float BuildField::enclosure_at(const float p[3], float floor_, const float n[3], float dir) const {
    float f[4];
    raw_at(p, f);
    // With no normal this is the DIRECTIONLESS answer, which is what the
    // air at the camera wants: a point in the middle of a room faces no way
    // at all, so the scalar is the whole of it and `cam_sky` is unchanged.
    return bg_enclosure_at(f[0], f[1], f[2], f[3], n ? n[0] : 0.0f, n ? n[1] : 0.0f,
                           n ? n[2] : 0.0f, n ? dir : 0.0f, floor_);
}

float BuildField::camera_enclosure(const float p[3], float floor_) {
    // THE AIR IS ONE POINT, AND ONE POINT AT 32 RAYS IS QUANTISED TO 1/32
    // (2026-12-03). Every surface in a room gets its answer from its own
    // lightmap; the air gets this, a single evaluation that multiplies the
    // haze and the mist over the WHOLE FRAME, so its quantisation is a
    // whole-frame step and a running mean only spreads each step over ten
    // frames instead of removing it. Measured on the hut snapshot with the
    // camera still: the frame's mean luma walked a four-level staircase 1.9
    // apart over a 5.7 luma range, and with `--no-fog --no-height-fog` the
    // SAME run spans 0.35 -- sixteen times less, and all of it the air. It
    // is the ray set's ROTATION that is re-rolled each frame, so the cure
    // is to average over rotations rather than to lengthen the memory:
    // twenty-four evenly spread turns of the same 32 rays cost twenty-four
    // sweeps at one point on the CPU once a frame, and unlike a longer
    // blend they add no lag when someone walks through a doorway. The
    // autocorrelation's Fibonacci lags (5, 8, 13, 21) are what named it --
    // the signature of a turn stepped by a golden sequence, which nothing
    // else in the frame was doing.
    float f[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    for (int t = 0; t < kCamTurns; ++t) {
        // EVENLY SPACED, AND THE COUNT IS SWEPT RATHER THAN REASONED.
        // The frame's mean |dLuma| over the turn count is NOT monotonic --
        // 1.357 (one turn), 0.961 (4), 1.053 (8), 0.204 (12), 0.285 (16),
        // 0.198 (24), 0.173 (32) -- so something resonates, and the
        // obvious suspect was the ray spiral's own golden-angle azimuths
        // lining up with an even rotation. **A golden step was tried and
        // is WORSE**: 0.883 (4), 1.070 (8), 0.527 (12), 0.253 (16),
        // against even spacing's 0.961 / 1.053 / 0.204 / 0.285. So the
        // resonance is real and that is not its cause; 24 is taken
        // because it is measured, twice (0.198 at 300 warm-up frames and
        // 0.193 at 1200), and is not next to a bad count on both sides as
        // 12 is.
        const float ang = float(t) * (6.28318531f / float(kCamTurns));
        const float ca = std::cos(ang), sa = std::sin(ang);
        // The frame's own turn, stepped round the circle: still decorrelated
        // frame to frame, and stratified within the frame.
        float g[4];
        raw_at_turn(p, g, turn_[0] * ca - turn_[1] * sa, turn_[0] * sa + turn_[1] * ca);
        for (int k = 0; k < 4; ++k) f[k] += g[k];
    }
    for (int k = 0; k < 4; ++k) f[k] *= 1.0f / float(kCamTurns);
    const float now = bg_enclosure_at(f[0], f[1], f[2], f[3], 0.0f, 0.0f, 0.0f, 0.0f, floor_);
    if (!cam_valid_) {
        cam_enc_ = now;
        cam_valid_ = true;
        return cam_enc_;
    }
    // The volume's own rule, for the one point the volume cannot answer: a
    // running mean while it is young, an exponential one after. Thirty-two
    // rays at ONE point has exactly the variance the field had, and it
    // scales the haze and the mist in the room, so unaccumulated the air
    // pulses while every surface holds still.
    const float a = (std::max)(kBgBlend, 1.0f / float(settle_ + 1));
    cam_enc_ += (now - cam_enc_) * a;
    return cam_enc_;
}

}  // namespace engine
