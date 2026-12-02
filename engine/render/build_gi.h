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
// in build_field.hlsl's cbuffer, which is THREE TIMES BG_BOXES (a centre and
// its yaw, the half extents and its yaw again, the pitch).
//
// It was 48 against a snapshot with 80 pieces placed, and a piece past the
// cap is silently not there -- light through a wall standing in front of
// you, and a set that changes as the camera walks. `BuildField::gather`
// reports when it binds now (ADR-010 decision 12); the shader rejects a box
// on its bounding sphere in a couple of compares, so the cost of a cap that
// is never reached is the reject and nothing else.
#define BG_BOXES 128
#define BG_RAYS 32
// The volume: 1 m cells, 64 x 32 x 64 m round the camera. A piece beyond its
// half extent contributes nothing, which is why the boxes are gathered within
// a shorter radius than that (BuildField::kGather).
#define BG_FX 64
#define BG_FY 32
#define BG_FZ 64
// AND A FINE LEVEL OVER A SMALLER BOX (ADR-010 decision 5, phase 4):
// 48 x 24 x 48 cells of 0.5 m, so 24 x 12 x 24 m round the camera, which
// is the room the player is in and the next one. Past it the coarse level
// takes over with a fade, both being estimates of the same function.
//
// ITS CELLS ARE NEARLY FREE AND ITS PASS IS NOT, which is what chose the
// box: at 1440p with 80 pieces in reach the second level costs 0.42 ms, of
// which about 0.34 is FIXED -- 3,072 cells cost 0.344 and 24,576 cost 0.424
// -- so the size is set by what a room needs rather than by the budget.
// 16 x 12 x 16 m is the room the player is in and the next one, and the
// hut's own numbers are identical at 24 m, so the larger box buys nothing.
//
// AN INTERLEAVED UPDATE WAS BUILT AND MEASURED TO DO NOTHING, twice, and
// that is worth more than the time it cost. Alternate CELLS leave every
// wave with active lanes, so the ray loop runs for the wave anyway (0.850
// -> 0.874 ms); alternate thread GROUPS skip properly and still bought
// nothing (0.899), because the cost is not the ray work. `stride` is kept
// at 1 and the mechanism stays, because the FIXED cost is the thing to
// attack and nobody has yet.
//
// MEASURED, which is what chose the pitch (`--leak-test`'s own rows, 384
// points on a room's surfaces where the enclosure averages 0.130): a 1 m
// lattice is wrong by 0.0702, FIFTY-FOUR PER CENT of the answer, and
// 0.5 m by 0.0262, twenty. The obvious cheaper fix is dead: shrinking the
// NORMAL BIAS alone, from a whole cell to half, leaves it at 51.6% --
// the bias is 2 points of the 54 and the trilinear sampling is the rest.
#define BG_GX 32
#define BG_GY 24
#define BG_GZ 32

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

// A RECIPROCAL, and on the GPU the cheap one. The slab test below is six
// divisions a ray, which at thirty-two rays and a hundred boxes is what this
// pass actually spends its time on; `rcp` is a quarter-rate instruction
// against a full divide's, and its one ULP cannot move a ray far enough to
// change which side of a 12 cm wall it passes. Nothing here feeds a hash, a
// save or the CPU's own answer -- the CPU evaluates a different point.
#ifdef __cplusplus
#define BG_RCP(x) (1.0f / (x))
#else
#define BG_RCP(x) rcp(x)
#endif

static const float kBgCell = 1.0f;
static const float kBgFine = 0.5f;
// How far into the fine level's own edge the two are blended, in metres.
static const float kBgFade = 2.0f;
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
// the world, and a doorway should not be worth one ray or two depending
// which way the hut happens to face.
//
// IT USED TO BE A FRESH HASH OF THE FRAME INDEX, on the grounds that "a
// whole-field wobble is what TAA averages best". That is backwards, and it
// made this the noisiest thing in the engine indoors. TAA removes error
// that is INDEPENDENT between neighbouring pixels -- its variance clamp
// then sees a neighbourhood spanning many independent draws -- and passes
// through error that is CORRELATED across that 3x3 neighbourhood, because
// the clamp box simply moves with the signal. This error is correlated over
// a metre of world, which is hundreds of pixels. It is the PCSS entry's own
// finding, read the other way round.
//
// Measured, standing in a hut with openings (`--shake 90`, fixed exposure,
// still camera, post-TAA): mean |dLuma| up to 7.19 a frame and 12.9% of
// pixels moving over 20 levels, against 0.09 and 0.005% with the layer off.
// A sealed room has no variance and open sky has none -- a room WITH
// OPENINGS is exactly where it is maximal, which is where people live.
//
// So the turn is now a low-discrepancy sequence across frames (R1, the
// golden ratio) and the volume ACCUMULATES. R1 rather than a hash because
// an accumulator wants its samples spread, not independent: successive
// turns are as far apart as a sequence can put them, so it converges
// instead of random walking. (The near field learned the same thing from
// the other side: its R2 sequence had to step once an UPDATE, or a probe
// re-traced the same directions sixteen frames running and blended them as
// new.)
static const float kBgTurn = 0.7853982f;

// The ray set's turn at a frame: `frac(n * phi)` over the turn's range. The
// CPU is the only caller -- the shader is handed the cosine and sine -- so
// it is spelled in double, where a long session cannot lose the sequence,
// and is not compiled as HLSL at all.
#ifdef __cplusplus
BG_FN float bg_turn_at(unsigned frame) {
    const double u = double(frame) * 0.6180339887498949;
    const double f = u - double(static_cast<long long>(u));
    return float(f) * kBgTurn;
}
#endif

// How much of each update is the NEW estimate. The field is an exponential
// average, so the per-frame STEP falls by about this factor: 7.19 -> ~0.7,
// under the shadow residual of 1.41 and an order below the complaint.
//
// It is a floor rather than the whole rule: until the volume has gathered
// that many samples the blend is 1/(n+1), a true running mean, so a still's
// sixteen warm-up frames average sixteen turns instead of keeping one, and
// a room that has just been walked into settles in a few frames rather than
// fading in over twenty.
static const float kBgBlend = 0.1f;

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
    const float ix = BG_RCP(ex), iy = BG_RCP(ey), iz = BG_RCP(ez);
    const float ax = (-hx - ox) * ix, bx2 = (hx - ox) * ix;
    const float ay = (-hy - oy) * iy, by2 = (hy - oy) * iy;
    const float az = (-hz - oz) * iz, bz2 = (hz - oz) * iz;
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

// A piece's own frame is a YAW and then a PITCH, and the pitch is only ever
// a roof's (ADR-010 decision 11; cp 1, sp 0 is no pitch and is every other
// kind). Local y is (0, cp, -sp) in the yawed frame and local z is
// (0, sp, cp), so a roof's local y is its plate normal and its local z runs
// up the slope. These two turn a vector into and out of that frame.
BG_FN void bg_pitch_in(float y, float z, float cp, float sp, BG_OUT_F oy, BG_OUT_F oz) {
    oy = y * cp - z * sp;
    oz = y * sp + z * cp;
}
BG_FN void bg_pitch_out(float y, float z, float cp, float sp, BG_OUT_F oy, BG_OUT_F oz) {
    oy = y * cp + z * sp;
    oz = -y * sp + z * cp;
}

// One box against every ray not already blocked, into `mask`. `dw` is the
// point less the box's centre, (cs, sn) the box's own x axis -- every pose is
// a yaw (ADR-009 decision 9c), so its z axis is (-sn, 0, cs) -- (cp, sp) its
// pitch about that x axis, and (ct, st) the turn of the whole ray set.
BG_FN BG_UINT bg_box_rays(BG_UINT mask, float dwx, float dwy, float dwz, float cs, float sn,
                          float cp, float sp, float hx, float hy, float hz, float ct, float st) {
    const float br = kBgReach + 1.733f * BG_MAX(BG_MAX(hx, hy), hz);
    if (dwx * dwx + dwy * dwy + dwz * dwz > br * br) return mask;
    // Into the box's own frame: the yaw, then the pitch. ONLY A ROOF HAS A
    // PITCH, so the transform is branched round rather than multiplied by
    // the identity: the box index is uniform across a thread group, so the
    // test is a scalar branch and the other eleven kinds in the table pay
    // nothing for the one that needed it.
    const float yx = dwx * cs + dwz * sn, yz = -dwx * sn + dwz * cs;
    const bool pitched = sp != 0.0f;
    float ox, oy, oz;
    ox = yx;
    if (pitched) bg_pitch_in(dwy, yz, cp, sp, oy, oz);
    else { oy = dwy; oz = yz; }
    BG_UNROLL for (int j = 0; j < BG_RAYS; ++j) {
        if (mask & (BG_UINT(1) << j)) continue;
        const float rx = kBgRay[3 * j], ry = kBgRay[3 * j + 1], rz = kBgRay[3 * j + 2];
        // The ray set's own turn first, then the box's yaw, then its pitch.
        const float wx = rx * ct - rz * st, wz = rx * st + rz * ct;
        const float dx = wx * cs + wz * sn, dz0 = -wx * sn + wz * cs;
        float dy, dz;
        if (pitched) bg_pitch_in(ry, dz0, cp, sp, dy, dz);
        else { dy = ry; dz = dz0; }
        if (bg_ray_hits(ox, oy, oz, dx, dy, dz, hx, hy, hz)) mask |= BG_UINT(1) << j;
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

// WHICH WAY THE OUTSIDE IS (ADR-010 decision 3). `bg_open` throws away the
// thing the rays already know -- a ray's DIRECTION is in hand the moment it
// is cast -- and that is why one scalar served every surface in a room
// whichever way it faced, and why a room read as a uniformly dim box rather
// than as a room lit from its door. A player said so: the light "lacked any
// cohesion besides the ambient occlusion".
//
// It is the mean escape direction LESS what a wholly open cell would give,
// so an unobstructed cell returns exactly zero and the world outside a
// building is bit for bit what it was. A sealed cell returns zero too (no
// ray escapes), so `--leak-test`'s sealed room cannot move either: the only
// cells this changes are the ones that are PARTLY open, which is what a
// doorway makes and what the whole decision is about.
//
// It is not an L1 spherical harmonic, though it is the same information.
// The reconstruction below is a modulation of the scalar rather than an SH
// evaluation, because the ray set covers a CAP (19 degrees below the
// horizon to the zenith) and not the sphere, so a cosine-weighted SH
// evaluation is meaningless for a normal pointing down -- it would take
// every ceiling in the world to black, which is the failure this layer has
// already had once.
BG_FN void bg_escape_dir(BG_UINT mask, float ct, float st, BG_OUT_F ox, BG_OUT_F oy, BG_OUT_F oz) {
    float ex = 0.0f, ey = 0.0f, ez = 0.0f;   // the rays that got out
    float ax = 0.0f, ay = 0.0f, az = 0.0f;   // every ray, open or not
    int open = 0;
    BG_UNROLL for (int k = 0; k < BG_RAYS; ++k) {
        const float rx = kBgRay[3 * k], ry = kBgRay[3 * k + 1], rz = kBgRay[3 * k + 2];
        ax += rx; ay += ry; az += rz;
        if (mask & (BG_UINT(1) << k)) continue;
        ex += rx; ey += ry; ez += rz;
        ++open;
    }
    // Everything here is in the UNTURNED frame, so the set's own turn is
    // applied once at the end instead of to every ray.
    const float inv = 1.0f / float(BG_RAYS);
    const float share = float(open) * inv;
    const float mx = ex * inv - share * ax * inv;
    const float my = ey * inv - share * ay * inv;
    const float mz = ez * inv - share * az * inv;
    ox = mx * ct - mz * st;
    oy = my;
    oz = mx * st + mz * ct;
}

// How strongly the direction modulates the scalar. 1 is the honest weight
// -- the vector is already scaled by how much gets out and how one-sided it
// is -- and it is a tunable because how much a room should read as lit from
// its door is a look decision, not a measurement. `l_build.x`.
static const float kBgDir = 1.0f;

// What is left of the outside FOR A SURFACE FACING `n`. `floor_` is what a
// sealed room keeps -- not 0, because a timber shell is boards with gaps
// between them and a windowless shed metering at the display's black is a
// hole in the picture rather than a dark room. A design call, so it is a
// tunable too.
BG_FN float bg_enclosure_at(float open, float mx, float my, float mz, float nx, float ny, float nz,
                            float dir, float floor_) {
    float v = open + dir * (mx * nx + my * ny + mz * nz);
    v = BG_MAX(0.0f, BG_MIN(1.0f, v));
    return floor_ + (1.0f - floor_) * v;
}

// What is left of the outside. `floor_` is what a SEALED room keeps -- not 0,
// because a timber shell is boards with gaps between them and a windowless
// shed metering at the display's black is a hole in the picture rather than a
// dark room. A design call, so it is a tunable.

// Could this box reach anywhere inside a sphere? The fill tests it once per
// THREAD GROUP rather than once per cell (build_field.hlsl): a box reaches
// about 16 m, which is a seventh of the volume, so six cells in seven were
// reading three float4 out of the constant buffer and rejecting them.
// `pad` is how far a cell's sample point can wander out of the group -- the
// escape below moves a point inside a piece to that piece's nearest face.
BG_FN bool bg_box_near(float dwx, float dwy, float dwz, float hx, float hy, float hz, float pad) {
    const float br = kBgReach + 1.733f * BG_MAX(BG_MAX(hx, hy), hz) + pad;
    return dwx * dwx + dwy * dwy + dwz * dwz <= br * br;
}

// The words of the group's own box mask: one bit a box, kept in index order
// so the escape below always leaves by the SAME piece. A compacted list
// would be built by atomics, whose order is not promised, and the field
// would wobble by whichever piece won the race.
#define BG_MASK_WORDS ((BG_BOXES + 31) / 32)

#endif
