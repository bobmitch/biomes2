// ---------------------------------------------------------------------------
// How much of the outside a BUILDING leaves a point: the construction layer's
// own half of the GI (ADR-009 phase 3, second attempt).
//
// Compiled BOTH as C++ and as HLSL, the trick water_wave.h and environment.h
// use. `cs_build_field` (shaders/build_field.hlsl) runs it over a volume of
// 1 m cells round the camera, which every lit shader then reads with one
// trilinear fetch; the CPU runs the same arithmetic once a frame at the
// camera, for the AIR there, where the haze's own rule already takes a
// scalar. Two consumers, one arithmetic -- the loop over boxes is written per
// language, because one reads a constant buffer and the other a vector, and
// the MEANING is here.
//
// WHY THIS IS NOT THE NEAR FIELD. Phase 3 told the near field and the
// sky-access flood that a building was there, by voxelising the pieces into
// their 1 m lattice. It cannot work, and the measurement that settled it is
// worth keeping: a closed 4 x 8 x 4 m room with a ONE metre doorway reads as
// SEALED (the flood says 255 m to the sky) and its floor is exactly 0 nits of
// ambient -- identical to walling the door up -- while the same room with a
// TWO metre doorway floods open and its floor is ~460 nits, flat, 95% of what
// it gets with the layer not told at all. A 72x step for one metre of door
// width, with no falloff on either side of it.
//
// THE FIELD BELOW IS ALSO ON A 1 m LATTICE AND THAT IS NOT THE SAME THING.
// The occupancy lattice quantised the GEOMETRY -- a cell is rock or it is
// air, so a 1 m door is sealed and a 2 m door is open sky. Here the geometry
// is exact (rays against the pieces' own oriented boxes) and only the SMOOTH
// RESULT is sampled on a grid and interpolated. Sampling a continuous
// function coarsely blurs it; it cannot invent a cliff.
//
// The scalar darkens the sky term through the hook the canopy map already
// uses (lighting.hlsli's gi_diffuse / gi_sky_visibility). Two things come
// free with it -- the walls still shadow the sun through the cascades, and
// nf_cover goes to 0 indoors, which gives a room back the local lights'
// bounce fill (a torch indoors).
// ---------------------------------------------------------------------------
#ifndef ENGINE_BUILD_GI_H
#define ENGINE_BUILD_GI_H

// Keep equal to BuildField's own constants (build_field.h) and to the array
// in build_field.hlsl's cbuffer, which is twice BG_BOXES.
#define BG_BOXES 48
#define BG_RAYS 32
// The volume: 1 m cells, 64 x 32 x 64 m round the camera. A piece beyond its
// half extent contributes nothing, which is why the boxes are gathered within
// a shorter radius than that (BuildField::kGather).
#define BG_FX 64
#define BG_FY 32
#define BG_FZ 64

#ifdef __cplusplus
#define BG_FN inline
#define BG_UINT unsigned
#define BG_UNROLL
#define BG_OUT_F float&
#define BG_MIN(a, b) ((a) < (b) ? (a) : (b))
#define BG_MAX(a, b) ((a) > (b) ? (a) : (b))
#else
#define BG_FN
#define BG_UINT uint
#define BG_UNROLL [unroll]
#define BG_OUT_F out float
#define BG_MIN(a, b) min(a, b)
#define BG_MAX(a, b) max(a, b)
#endif

static const float kBgCell = 1.0f;
// How far a ray looks for a piece. A room is what this measures; past it a
// wall is somebody else's and the terrain's own sky visibility has it.
static const float kBgReach = 14.0f;
// A sample point can sit ON a piece's surface -- the CPU's is wherever the
// camera is, and a cell centre can land a hair off a wall -- so the box it
// touches is entered at t ~ 0. Nearer than this is itself. It is small
// because the field's cells are in the AIR: the per-pixel version this
// replaced had to skip the first 6 cm along EVERY ray, since every shaded
// point sits on a surface, and that brightened a band at the foot of every
// wall -- a shadow lighter the closer you got to the thing casting it.
static const float kBgSelf = 0.02f;

// AN EQUAL-AREA SPIRAL over the cap from 19 degrees BELOW the horizon to
// straight up, azimuths stepped by the golden angle: equal solid angle each,
// so every ray is worth the same and `bg_open` is a bit count.
//
// RINGS WERE WRONG, and the way they were wrong is the thing to remember. A
// ring puts several rays at ONE elevation, so a horizontal slot -- the few
// centimetres between a deck laid on uneven ground and the wall standing on
// it -- is either missed by all of them or passed by all of them. In
// --leak-test's hut, whose four floor tiles each sit at their own patch of
// ground, a ring at 4 degrees down passed under the walls everywhere and
// made a sealed room read 42% open. A spiral has no two rays at the same
// elevation, so a 5 cm slot 2 m off (1.4 degrees of elevation) costs about
// what it should: one ray in thirty-two, or none.
//
// It reaches BELOW the horizon because that is where a doorway is. A ray
// that escapes downward sees the lit ground outside, which this scalar
// carries as surely as it carries the sky; and the weights are solid angle
// rather than a cosine lobe about +y, because the scalar is applied whatever
// way the surface faces. A cosine lobe weighted the zenith so heavily that a
// doorway was worth almost nothing.
//
// Flat, three floats a ray: an array of vectors cannot be spelled the same
// way in both languages.
static const float kBgRay[BG_RAYS * 3] = {
       0.9471f,  -0.3211f,    0.0000f,    -0.7081f,  -0.2791f,    0.6486f,
       0.0849f,  -0.2372f,   -0.9677f,     0.5967f,  -0.1952f,    0.7783f,
      -0.9731f,  -0.1533f,   -0.1721f,     0.8385f,  -0.1114f,   -0.5334f,
      -0.2590f,  -0.0694f,    0.9634f,    -0.4607f,  -0.0275f,   -0.8871f,
       0.9392f,   0.0145f,    0.3430f,    -0.9229f,   0.0564f,    0.3809f,
       0.4218f,   0.0983f,   -0.9013f,     0.2963f,   0.1403f,    0.9447f,
      -0.8507f,   0.1822f,   -0.4930f,     0.9518f,   0.2241f,   -0.2093f,
      -0.5544f,   0.2661f,    0.7886f,    -0.1223f,   0.3080f,   -0.9435f,
       0.7163f,   0.3500f,    0.6037f,    -0.9192f,   0.3919f,    0.0380f,
       0.6386f,   0.4338f,   -0.6355f,    -0.0406f,   0.4758f,    0.8786f,
      -0.5482f,   0.5177f,   -0.6569f,     0.8213f,   0.5596f,    0.1105f,
      -0.6557f,   0.6016f,    0.4562f,     0.1680f,   0.6435f,   -0.7468f,
       0.3620f,   0.6855f,    0.6317f,    -0.6537f,   0.7274f,   -0.2086f,
       0.5799f,   0.7693f,   -0.2679f,    -0.2257f,   0.8113f,    0.5393f,
      -0.1765f,   0.8532f,   -0.4908f,     0.3946f,   0.8952f,    0.2074f,
      -0.3376f,   0.9371f,    0.0890f,     0.1102f,   0.9790f,   -0.1713f};

// The spiral's neighbours are the golden angle apart, so there is no ring to
// line up with a wall; the turn is kept because the set is still FIXED in
// the world, and a whole-field wobble is what TAA averages best.
static const float kBgTurn = 0.7853982f;

// Written as a shift DOWN: at BG_RAYS 32 the obvious (1 << BG_RAYS) - 1
// shifts a 32-bit word by its own width, which is undefined in both
// languages and on this compiler quietly gives 0.
static const BG_UINT kBgAll = BG_UINT(0xFFFFFFFF) >> (32 - BG_RAYS);

// Does the ray leave the box? Everything is in the box's own frame.
BG_FN bool bg_ray_hits(float ox, float oy, float oz, float dx, float dy, float dz,
                       float hx, float hy, float hz) {
    // A ray straight up has x and z exactly zero, and the inf a reciprocal
    // gives then multiplies a zero extent into a NaN. Pushed off zero rather
    // than branched on: the branch was measured and cost 3 ms of a 720p frame
    // in a room, where this costs nothing.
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

// A sample point INSIDE a piece: how far, and which way, to the nearest face,
// in the box's own frame. A cell centre lands inside a wall or a deck now and
// then, and a point inside a box has every ray hit it, so without this a
// deck's own cells read as a sealed room and the trilinear fetch drags the
// floor above them dark. (0,0,0) if the point is outside.
BG_FN void bg_box_escape(float ox, float oy, float oz, float hx, float hy, float hz,
                         BG_OUT_F px, BG_OUT_F py, BG_OUT_F pz) {
    px = 0.0f;
    py = 0.0f;
    pz = 0.0f;
    if (ox < -hx || ox > hx || oy < -hy || oy > hy || oz < -hz || oz > hz) return;
    const float gx = hx - BG_MAX(ox, -ox) + 0.01f;
    const float gy = hy - BG_MAX(oy, -oy) + 0.01f;
    const float gz = hz - BG_MAX(oz, -oz) + 0.01f;
    if (gx <= gy && gx <= gz) px = ox >= 0.0f ? gx : -gx;
    else if (gy <= gz)        py = oy >= 0.0f ? gy : -gy;
    else                      pz = oz >= 0.0f ? gz : -gz;
}

// One box against every ray not already blocked, into `mask`. `dw` is the
// point less the box's centre, (cs, sn) the box's own x axis -- every pose is
// a yaw (ADR-009 decision 9c), so its z axis is (-sn, 0, cs) -- and (ct, st)
// the turn of the whole ray set.
BG_FN BG_UINT bg_box_rays(BG_UINT mask, float dwx, float dwy, float dwz, float cs, float sn,
                          float hx, float hy, float hz, float ct, float st) {
    const float br = kBgReach + 1.733f * BG_MAX(BG_MAX(hx, hy), hz);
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

// The share of the outside that is still open: every ray is worth the same
// solid angle, so this is how many of them got out.
BG_FN float bg_open(BG_UINT mask) {
    if (mask == 0) return 1.0f;
    int open = 0;
    BG_UNROLL for (int k = 0; k < BG_RAYS; ++k)
        if (!(mask & (BG_UINT(1) << k))) ++open;
    return float(open) * (1.0f / float(BG_RAYS));
}

// What is left of the outside. `floor_` is what a SEALED room keeps -- not 0,
// because a timber shell is boards with gaps between them and a windowless
// shed metering at the display's black is a hole in the picture rather than a
// dark room. A design call, so it is a tunable.
BG_FN float bg_enclosure(float open, float floor_) { return floor_ + (1.0f - floor_) * open; }

#endif
