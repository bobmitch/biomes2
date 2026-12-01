// ---------------------------------------------------------------------------
// How much of the outside a BUILDING leaves a point: the construction layer's
// own half of the GI (ADR-009 phase 3, second attempt).
//
// Compiled BOTH as C++ and as HLSL, the trick water_wave.h and environment.h
// use and for the same reason: the shader scales the light on every SURFACE
// in a room, and the CPU scales the light in its AIR (one evaluation at the
// camera, where the haze's own rule already takes a scalar). Two consumers,
// one arithmetic -- the loop over boxes is written per language, because one
// reads a constant buffer and the other a vector, and the MEANING is here.
//
// WHY THIS IS NOT THE NEAR FIELD. Phase 3 told the near field and the
// sky-access flood that a building was there, by voxelising the pieces into
// their 1 m lattice. It cannot work, and the measurement that settled it is
// worth keeping: a closed 4 x 8 x 4 m room with a ONE metre doorway reads as
// SEALED (the flood says 255 m to the sky) and its floor is exactly 0 nits of
// ambient -- identical to walling the door up -- while the same room with a
// TWO metre doorway floods open and its floor is ~460 nits, flat, 95% of what
// it gets with the layer not told at all. A 72x step for one metre of door
// width, with no falloff on either side of it. A 1 m lattice cannot represent
// a doorway, and a finer probe tier would need 0.5 m probes AND a 0.25 m
// occupancy volume -- the whole near field again, for rooms that have no
// windows, nothing emitting and nothing in them.
//
// So the pieces are out of the near field and out of the flood, and what is
// left is ONE SCALAR that darkens the sky term, through the hook the canopy
// map already uses (lighting.hlsli's gi_diffuse / gi_sky_visibility). No
// lattice at all: the rays are cast against the pieces' own oriented boxes,
// so it is exact at any wall thickness and any angle, and a continuous scalar
// cannot produce a cliff. Two things come free with it -- the walls still
// shadow the sun through the cascades, and nf_cover goes to 0 indoors, which
// gives a room back the local lights' bounce fill (a torch indoors).
//
// THE CRUDE VERSION, deliberately: no cache, the boxes nearest the camera in
// the shadow constants (so not one root signature changed), and the rays cast
// per pixel. If it reads well in play it becomes a static per-structure field
// recomputed on the Structures generation bump, read trilinearly.
// ---------------------------------------------------------------------------
#ifndef ENGINE_BUILD_GI_H
#define ENGINE_BUILD_GI_H

// Keep equal to BUILD_GI_BOXES in shadow.hlsli's cbuffer (twice it, two
// float4 a box) and to Renderer's kBuildGiBoxes.
#define BG_BOXES 48
#define BG_RAYS 17

#ifdef __cplusplus
#include <cmath>
#include <cstring>
#define BG_FN inline
#define BG_UINT unsigned
#define BG_UNROLL
#define BG_MIN(a, b) ((a) < (b) ? (a) : (b))
#define BG_MAX(a, b) ((a) > (b) ? (a) : (b))
#else
#define BG_FN
#define BG_UINT uint
#define BG_UNROLL [unroll]
#define BG_MIN(a, b) min(a, b)
#define BG_MAX(a, b) max(a, b)
#endif

// How far a ray looks for a piece. A room is what this measures; past it a
// wall is somebody else's and the terrain's own sky visibility has it.
static const float kBgReach = 14.0f;
// A shaded point sits ON a piece's surface -- a floor's deck, a wall's face
// -- so the box it belongs to is entered at t ~ 0. Nearer than this is itself.
static const float kBgSelf = 0.06f;

// Two rings and the zenith, over the hemisphere above. The weights are the
// SOLID ANGLE each ray stands for and not a cosine lobe about +y, because
// this scalar is applied whatever way the surface faces -- a cosine lobe
// weighted the zenith so heavily that a doorway, which is mostly at and
// below eye level, was worth almost nothing, and a doorway is the thing a
// room is lit by. Flat, three floats a ray: an array of vectors cannot be
// spelled the same way in both languages.
static const float kBgRay[BG_RAYS * 3] = {
     0.0000f, 1.0000f,  0.0000f,
    // 60 degrees up, eight ways round
     0.5000f, 0.8660f,  0.0000f,   0.3536f, 0.8660f,  0.3536f,
     0.0000f, 0.8660f,  0.5000f,  -0.3536f, 0.8660f,  0.3536f,
    -0.5000f, 0.8660f,  0.0000f,  -0.3536f, 0.8660f, -0.3536f,
     0.0000f, 0.8660f, -0.5000f,   0.3536f, 0.8660f, -0.3536f,
    // 18 degrees: a doorway, a window, the gap under an eave. Offset half a
    // step so the two rings do not line up.
     0.8787f, 0.3090f,  0.3640f,   0.3640f, 0.3090f,  0.8787f,
    -0.3640f, 0.3090f,  0.8787f,  -0.8787f, 0.3090f,  0.3640f,
    -0.8787f, 0.3090f, -0.3640f,  -0.3640f, 0.3090f, -0.8787f,
     0.3640f, 0.3090f, -0.8787f,   0.8787f, 0.3090f, -0.3640f};

static const float kBgRayW[BG_RAYS] = {
    0.0670f,
    0.0432f, 0.0432f, 0.0432f, 0.0432f, 0.0432f, 0.0432f, 0.0432f, 0.0432f,
    0.0734f, 0.0734f, 0.0734f, 0.0734f, 0.0734f, 0.0734f, 0.0734f, 0.0734f};
static const float kBgRayWSum = 0.9998f;
// The rings are 45 degrees apart in azimuth, so a turn over that much is
// the whole of the quantisation (build_gi.hlsli jitters by it).
static const float kBgTurn = 0.7853982f;

BG_FN bool bg_ray_hits(float ox, float oy, float oz, float dx, float dy, float dz,
                       float hx, float hy, float hz) {
    // A ray straight up has x and z exactly zero, and the inf a reciprocal
    // gives then multiplies a zero extent into a NaN. Pushed off zero rather
    // than branched on: the branch was measured and cost 3 ms of a 720p
    // frame in a room, where this costs nothing.
    const float ex = dx >= 0.0f ? BG_MAX(dx, 1e-6f) : BG_MIN(dx, -1e-6f);
    const float ey = dy >= 0.0f ? BG_MAX(dy, 1e-6f) : BG_MIN(dy, -1e-6f);
    const float ez = dz >= 0.0f ? BG_MAX(dz, 1e-6f) : BG_MIN(dz, -1e-6f);
    const float ax = (-hx - ox) / ex, bx2 = (hx - ox) / ex;
    const float ay = (-hy - oy) / ey, by2 = (hy - oy) / ey;
    const float az = (-hz - oz) / ez, bz2 = (hz - oz) / ez;
    const float tmin = BG_MAX(BG_MAX(BG_MIN(ax, bx2), BG_MIN(ay, by2)), BG_MIN(az, bz2));
    const float tmax = BG_MIN(BG_MIN(BG_MAX(ax, bx2), BG_MAX(ay, by2)), BG_MAX(az, bz2));
    return tmax >= BG_MAX(tmin, kBgSelf) && tmin < kBgReach;
}

// One box against every ray not already blocked, into `mask`. `dw` is the
// point less the box's centre, (cs, sn) the box's own x axis -- every pose is
// a yaw (ADR-009 decision 9c), so its z axis is (-sn, 0, cs) -- and (ct, st)
// the turn of the whole ray set.
BG_FN BG_UINT bg_box_rays(BG_UINT mask, float dwx, float dwy, float dwz, float cs, float sn,
                          float hx, float hy, float hz, float ct, float st) {
    // Entirely below the point, or out of reach: every ray looks up.
    if (dwy > hy + 0.05f) return mask;
    const float br = kBgReach + 1.733f * (hx > hy ? (hx > hz ? hx : hz) : (hy > hz ? hy : hz));
    if (dwx * dwx + dwy * dwy + dwz * dwz > br * br) return mask;
    // Into the box's own frame.
    const float ox = dwx * cs + dwz * sn, oy = dwy, oz = -dwx * sn + dwz * cs;
    BG_UNROLL for (int j = 0; j < BG_RAYS; ++j) {
        if (mask & (BG_UINT(1) << j)) continue;
        const float rx = kBgRay[3 * j], ry = kBgRay[3 * j + 1], rz = kBgRay[3 * j + 2];
        // The ray set's own turn first, then the box's.
        const float wx = rx * ct - rz * st, wz = rx * st + rz * ct;
        if (bg_ray_hits(ox, oy, oz, wx * cs + wz * sn, ry, -wx * sn + wz * cs, hx, hy, hz))
            mask |= BG_UINT(1) << j;
    }
    return mask;
}

static const BG_UINT kBgAll = (BG_UINT(1) << BG_RAYS) - BG_UINT(1);

// What is left of the sky, given which rays were blocked: `floor` is what a
// SEALED room keeps. Not 0 -- a timber shell is boards with gaps between
// them, and a windowless shed metering at the display's black is a hole in
// the picture rather than a dark room. A design call, so it is a tunable.
BG_FN float bg_enclosure(BG_UINT mask, float floor_) {
    if (mask == 0) return 1.0f;
    float open = 0.0f;
    BG_UNROLL for (int k = 0; k < BG_RAYS; ++k)
        if (!(mask & (BG_UINT(1) << k))) open += kBgRayW[k];
    const float f = open / kBgRayWSum;
    return floor_ + (1.0f - floor_) * f;
}

#endif
