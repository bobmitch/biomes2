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
//
// 128 WAS STILL A CLIFF, and A SECOND STOREY IS ENOUGH TO FALL OFF IT
// (2026-12-03). 128 pieces is one 12 x 12 m room; the gather is the NEAREST
// 128 within kGather of the CAMERA, so a room's own far walls are the first
// thing dropped when anything else is built nearby. --leak-test's hall:
// building a storey ON TOP of it took the identical ground floor, from the
// identical camera, from 18.2x down to 3.8x at `128 of 204 boxes CAPPED`.
// At 512 the same room reads 58.1x. What it costs is real and linear -- the
// piece loop is O(n) PER RAY -- so the two-storey hall went 4.67 -> 5.80 ms
// a frame at 720p for the 76 boxes it had been dropping, and a house of a
// thousand pieces wants a per-block list rather than a bigger number here
// (gaps.md).
#define BG_BOXES 512
#define BG_RAYS 32
// HOW MANY FACES A PIECE'S SURFACE CACHE CARRIES (docs/adr-012 phase 1).
// A face is a quad of the mesh and every kind in the table is six quads,
// so this is `kMaxFaces` in piece_table.h said where the shader can see
// it -- build_lightmap.cpp static_asserts the two equal, because the two
// headers do not include each other and a stride copied without a check
// is the gotcha this layer's history is made of.
#define BG_FACES 6
// HOW MANY TIMES THE ESCAPE IS TRIED, and it was once. PIECES OVERLAP ON
// PURPOSE -- ADR-009 asserts that a wall driven through a wall is ALLOWED,
// because a zero-thickness skeleton makes every ordinary join
// interpenetrate, and players decorate with it besides -- so a point
// pushed out of the first piece that holds it can land inside the second.
// One pass therefore leaves the point INSIDE a box, every ray hits it, and
// it reads SEALED: through the trilinear fetch that drags the surface above
// it dark, which is the exact failure the escape exists to prevent, at
// every deliberate intersection. Measured (`--build-test` 21e): a point
// inside two crossed walls read 0.050 of the outside open -- the floor a
// sealed room keeps -- where one wall alone leaves it 0.525.
//
// Three passes, and the loop stops the moment nothing moves, so the
// ordinary case of a point inside nothing pays one sweep as before.
// Two is enough for the crossing that prompted it -- the two escapes are
// along the two walls' own normals, which are square to each other, so
// the second cannot put the point back inside the first -- and three
// clears a wall, a floor and a post meeting at one lattice point, which
// is as many as a 1 m lattice point can plausibly be inside at once.
#define BG_ESCAPE_PASSES 3
// HOW MANY EMISSIVE PIECES one cell's rays may find (ADR-010 decision 7).
// An emitter is an ordinary box in the list above -- it occludes like any
// other -- and this is a short side list of (colour, which box), so its
// geometry is never carried twice. A piece past BG_BOXES is not in the
// field at all and so cannot be in this either; `BuildField::capped`
// already says when that binds.
#define BG_EMITS 16
// The volume: 1 m cells, 64 x 32 x 64 m round the camera. A piece beyond its
// half extent contributes nothing, which is why the boxes are gathered within
// a shorter radius than that (BuildField::kGather).
#define BG_FX 64
#define BG_FY 32
#define BG_FZ 64
// AND A FINE LEVEL OVER A SMALLER BOX (ADR-010 decision 5, phase 4):
// 32 x 24 x 32 cells of 0.5 m, so 16 x 12 x 16 m round the camera, which
// is the room the player is in and the next one. Past it the coarse level
// takes over with a fade, both being estimates of the same function.
//
// ITS CELLS ARE NEARLY FREE AND ITS PASS IS NOT, which is what chose the
// box -- and WHY they are nearly free was got wrong for a while and is
// worth having right here, because three optimisations were judged
// against the wrong reason. The pass is UNDER-OCCUPIED at this size, not
// fixed-cost: 3,072 cells is 48 thread groups, each thread walking up to
// 128 boxes out of a constant buffer, and 48 groups cannot keep the
// machine busy, so most of the 0.33 ms it takes is the machine waiting.
// Measured at a CONSTANT BOX with the cell shrunk instead, so every cell
// added does the same work as the ones already there (ADR-010 A2):
// 3,072 cells 0.326 ms, 24,576 0.405, 82,944 0.865, 196,608 1.681 --
// nearly flat to the shipping size and then LINEAR, at 7.2 ns a cell.
// The shipping size sits just under the knee.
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
#include <cmath>
#define BG_FN inline
#define BG_UINT unsigned
#define BG_UNROLL
#define BG_OUT_F float&
#define BG_OUT_I int&
#define BG_MIN(a, b) ((a) < (b) ? (a) : (b))
#define BG_MAX(a, b) ((a) > (b) ? (a) : (b))
#else
#define BG_FN
#define BG_UINT uint
#define BG_UNROLL [unroll]
#define BG_OUT_F out float
#define BG_OUT_I out int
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
#define BG_SQRT(x) std::sqrt(x)
#else
#define BG_RCP(x) rcp(x)
#define BG_SQRT(x) sqrt(x)
#endif

static const float kBgCell = 1.0f;
static const float kBgFine = 0.5f;
// How far into the fine level's own edge the two are blended, in metres.
static const float kBgFade = 2.0f;
// How far a ray looks for a piece. A room is what this measures; past it a
// wall is somebody else's and the terrain's own sky visibility has it.
// 14 m was chosen when "a room" meant --leak-test's 4 m hut, and a
// 12 x 12 x 4 m hall has a 17.4 m diagonal -- so this was the obvious
// suspect for a hall that would not go dark. MEASURED AT 40 m IT IS WORTH
// NOTHING (the hall 30.5 nits against 30.7), because a fine ray merges to
// the coarse level at kNfSplit anyway. The leak is the LINE-OF-SIGHT tests,
// which march the occupancy volume and so cannot see a piece at all.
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

// AND A SECOND RAY SET, OVER THE WHOLE SPHERE, for the emitters (phase 6).
//
// The set above reaches 19 degrees below the horizon because it is
// measuring the SKY, and the sky is never underfoot. A LAMP IS. The first
// version of the emissive pass shared the cap set and painted every
// ceiling in a lit room black -- a cell under the roof needs rays
// pointing steeply DOWN to see a lamp at waist height, and the cap has
// none at all. A lamp on a wall lighting the floor misses by the same
// arithmetic: 0.5 m below and 1 m along is 27 degrees down.
//
// So the emissive pass gets its own set: a 32-point Fibonacci sphere,
// equal solid angle each as the cap's spiral is, so the same mean is
// still a mean and the same accumulation still accumulates. The two sets
// are independent estimates of different questions and need not agree.
// Checked: summing max(0, ray.y) over it and scaling by 4 pi / 32 gives
// 3.1416, which is the cosine-weighted hemisphere exactly.
static const float kBgSphere[BG_RAYS * 3] = {
       0.2480f,    0.9688f,    0.0000f,     -0.3117f,    0.9062f,    0.2856f,
       0.0469f,    0.8438f,   -0.5347f,      0.3798f,    0.7812f,    0.4954f,
      -0.6846f,    0.7188f,   -0.1211f,      0.6367f,    0.6562f,   -0.4050f,
      -0.2089f,    0.5938f,    0.7771f,     -0.3905f,    0.5312f,   -0.7519f,
       0.8297f,    0.4688f,    0.3030f,     -0.8446f,    0.4062f,    0.3487f,
       0.3980f,    0.3438f,   -0.8505f,      0.2872f,    0.2812f,    0.9156f,
      -0.8443f,    0.2188f,   -0.4893f,      0.9647f,    0.1562f,   -0.2121f,
      -0.5726f,    0.0938f,    0.8145f,     -0.1284f,    0.0312f,   -0.9912f,
       0.7643f,   -0.0312f,    0.6441f,     -0.9947f,   -0.0938f,    0.0411f,
       0.7001f,   -0.1562f,   -0.6967f,     -0.0451f,   -0.2188f,    0.9747f,
      -0.6148f,   -0.2812f,   -0.7368f,      0.9307f,   -0.3438f,    0.1252f,
      -0.7501f,   -0.4062f,    0.5219f,      0.1939f,   -0.4688f,   -0.8618f,
       0.4212f,   -0.5312f,    0.7351f,     -0.7666f,   -0.5938f,   -0.2446f,
       0.6850f,   -0.6562f,   -0.3165f,     -0.2684f,   -0.7188f,    0.6414f,
      -0.2113f,   -0.7812f,   -0.5874f,      0.4751f,   -0.8438f,    0.2497f,
      -0.4088f,   -0.9062f,    0.1078f,      0.1341f,   -0.9688f,   -0.2086f};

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

// Further than any ray goes: "it missed".
static const float kBgFar = 1.0e9f;
// A COLLINEAR HIT IS THE SAME HIT. An emitter is in the box list too, so
// it occludes itself at exactly its own entry distance, and two pieces
// that meet at a join often enter within a hair of each other. A box
// counts as being IN FRONT of an emitter only by more than this.
static const float kBgAhead = 1.0e-3f;
// Irradiance from a mean radiance, which is the cosine-weighted integral
// of a uniform hemisphere -- the same kPi the sky term is multiplied by
// in lighting.hlsli, for the same reason and with the same convention.
static const float kBgPi = 3.14159265f;

// HOW FAR ALONG THE RAY THE BOX IS ENTERED, kBgFar if it is not. The
// slab test the whole layer rests on, and the entry distance is what it
// computes anyway: `bg_ray_hits` threw it away, which was free while
// every box was an occluder and nothing more. An EMITTER has to be the
// NEAREST thing along the ray to be seen -- a lamp behind a wall lights
// nothing, and a lamp in front of a wall lights everything -- and those
// two cases are told apart by t and by nothing else. A mask cannot do
// it: both say "this ray met two boxes".
BG_FN float bg_ray_t(float ox, float oy, float oz, float dx, float dy, float dz,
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
    const float t0 = BG_MAX(tmin, kBgSelf);
    return (tmax >= t0 && tmin < kBgReach) ? t0 : kBgFar;
}

// THE SAME, AND WHICH SLAB THE RAY CAME IN THROUGH (ADR-012 phase 5):
// axis * 2 + (the +h face ? 1 : 0), in the box's own frame. A bounce has
// to read the mean of the face it actually hit -- a wall's outside is in
// daylight and its inside is not -- and the entry axis is whichever of
// the three near planes is the LAST one crossed, which is the max the
// slab test already takes. It is -1 when the ray misses.
BG_FN float bg_ray_t_face(float ox, float oy, float oz, float dx, float dy, float dz,
                          float hx, float hy, float hz, BG_OUT_I face) {
    face = -1;
    const float ex = dx >= 0.0f ? BG_MAX(dx, 1e-6f) : BG_MIN(dx, -1e-6f);
    const float ey = dy >= 0.0f ? BG_MAX(dy, 1e-6f) : BG_MIN(dy, -1e-6f);
    const float ez = dz >= 0.0f ? BG_MAX(dz, 1e-6f) : BG_MIN(dz, -1e-6f);
    const float ix = BG_RCP(ex), iy = BG_RCP(ey), iz = BG_RCP(ez);
    const float ax = (-hx - ox) * ix, bx2 = (hx - ox) * ix;
    const float ay = (-hy - oy) * iy, by2 = (hy - oy) * iy;
    const float az = (-hz - oz) * iz, bz2 = (hz - oz) * iz;
    const float nx = BG_MIN(ax, bx2), ny = BG_MIN(ay, by2), nz = BG_MIN(az, bz2);
    const float tmin = BG_MAX(BG_MAX(nx, ny), nz);
    const float tmax = BG_MIN(BG_MIN(BG_MAX(ax, bx2), BG_MAX(ay, by2)), BG_MAX(az, bz2));
    const float t0 = BG_MAX(tmin, kBgSelf);
    if (!(tmax >= t0 && tmin < kBgReach)) return kBgFar;
    // Which near plane was the last crossed, and the sign says which of
    // that axis's two faces it is: entering at -h means the ray is going
    // the +way, so it came in through the -h face.
    if (nx >= ny && nx >= nz)      face = ax <= bx2 ? 0 : 1;
    else if (ny >= nz)             face = ay <= by2 ? 2 : 3;
    else                           face = az <= bz2 ? 4 : 5;
    return t0;
}

// Does the ray leave the box? What every occluder asks, and the only
// thing the layer asked before emitters existed.
BG_FN bool bg_ray_hits(float ox, float oy, float oz, float dx, float dy, float dz,
                       float hx, float hy, float hz) {
    return bg_ray_t(ox, oy, oz, dx, dy, dz, hx, hy, hz) < kBgFar;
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

// Could this box reach the point at all? Its bounding sphere plus a ray's
// own reach, which is the first thing every loop over boxes asks.
BG_FN bool bg_box_in_reach(float dwx, float dwy, float dwz, float hx, float hy, float hz) {
    const float br = kBgReach + 1.733f * BG_MAX(BG_MAX(hx, hy), hz);
    return dwx * dwx + dwy * dwy + dwz * dwz <= br * br;
}

// The point, in the box's own frame: the yaw, then the pitch. ONLY A ROOF
// HAS A PITCH, so the transform is branched round rather than multiplied
// by the identity -- the box index is uniform across a thread group, so
// the test is a scalar branch and the other eleven kinds in the table pay
// nothing for the one that needed it.
BG_FN void bg_box_point(float dwx, float dwy, float dwz, float cs, float sn, float cp, float sp,
                        BG_OUT_F ox, BG_OUT_F oy, BG_OUT_F oz) {
    const float yx = dwx * cs + dwz * sn, yz = -dwx * sn + dwz * cs;
    ox = yx;
    if (sp != 0.0f) bg_pitch_in(dwy, yz, cp, sp, oy, oz);
    else { oy = dwy; oz = yz; }
}

// STEP A WORLD POINT OUT OF ONE BOX, if that box holds it: true and the
// world delta that takes it out, false and zero if it does not. `dw` is
// the point less the box's centre, as every loop over boxes has it. The
// bounding-sphere reject is inside it, because the five callers that had
// this written out longhand each carried their own copy of it.
BG_FN bool bg_escape_box(float dwx, float dwy, float dwz, float cs, float sn, float cp, float sp,
                         float hx, float hy, float hz, BG_OUT_F ex, BG_OUT_F ey, BG_OUT_F ez) {
    ex = 0.0f;
    ey = 0.0f;
    ez = 0.0f;
    if (dwx * dwx + dwy * dwy + dwz * dwz > hx * hx + hy * hy + hz * hz + 0.2f) return false;
    float ox, oy, oz;
    bg_box_point(dwx, dwy, dwz, cs, sn, cp, sp, ox, oy, oz);
    float px, py, pz;
    bg_box_escape(ox, oy, oz, hx, hy, hz, px, py, pz);
    if (px == 0.0f && py == 0.0f && pz == 0.0f) return false;
    // Back out of the box's frame: the pitch, then the yaw.
    float qy = py, qz = pz;
    if (sp != 0.0f) bg_pitch_out(py, pz, cp, sp, qy, qz);
    ex = px * cs - qz * sn;
    ey = qy;
    ez = px * sn + qz * cs;
    return true;
}

// Ray `j` of a set, in the WORLD: the set's own turn and nothing else.
// What a cell actually looked along, which is what a direction payload
// and a cosine weight both need.
BG_FN void bg_ray_world(int j, float ct, float st, BG_OUT_F wx, BG_OUT_F wy, BG_OUT_F wz) {
    const float rx = kBgRay[3 * j], ry = kBgRay[3 * j + 1], rz = kBgRay[3 * j + 2];
    wx = rx * ct - rz * st;
    wy = ry;
    wz = rx * st + rz * ct;
}
BG_FN void bg_sphere_world(int j, float ct, float st, BG_OUT_F wx, BG_OUT_F wy, BG_OUT_F wz) {
    const float rx = kBgSphere[3 * j], ry = kBgSphere[3 * j + 1], rz = kBgSphere[3 * j + 2];
    wx = rx * ct - rz * st;
    wy = ry;
    wz = rx * st + rz * ct;
}

// A world direction into a box's own frame: the yaw, then the pitch.
BG_FN void bg_dir_in_box(float wx, float wy, float wz, float cs, float sn, float cp, float sp,
                         BG_OUT_F dx, BG_OUT_F dy, BG_OUT_F dz) {
    dx = wx * cs + wz * sn;
    const float dz0 = -wx * sn + wz * cs;
    if (sp != 0.0f) bg_pitch_in(wy, dz0, cp, sp, dy, dz);
    else { dy = wy; dz = dz0; }
}

// Ray `j` of the cap set, turned and taken into the box's own frame. It
// is separated from the point's transform because every loop over boxes
// does the point once and this thirty-two times.
BG_FN void bg_box_ray(int j, float ct, float st, float cs, float sn, float cp, float sp,
                      BG_OUT_F dx, BG_OUT_F dy, BG_OUT_F dz) {
    float wx, wy, wz;
    bg_ray_world(j, ct, st, wx, wy, wz);
    bg_dir_in_box(wx, wy, wz, cs, sn, cp, sp, dx, dy, dz);
}
// The same for the sphere set the emitters use.
BG_FN void bg_box_sray(int j, float ct, float st, float cs, float sn, float cp, float sp,
                       BG_OUT_F dx, BG_OUT_F dy, BG_OUT_F dz) {
    float wx, wy, wz;
    bg_sphere_world(j, ct, st, wx, wy, wz);
    bg_dir_in_box(wx, wy, wz, cs, sn, cp, sp, dx, dy, dz);
}

// One box against every ray not already blocked, into `mask`. `dw` is the
// point less the box's centre, (cs, sn) the box's own x axis -- every pose is
// a yaw (ADR-009 decision 9c), so its z axis is (-sn, 0, cs) -- (cp, sp) its
// pitch about that x axis, and (ct, st) the turn of the whole ray set.
BG_FN BG_UINT bg_box_rays(BG_UINT mask, float dwx, float dwy, float dwz, float cs, float sn,
                          float cp, float sp, float hx, float hy, float hz, float ct, float st) {
    if (!bg_box_in_reach(dwx, dwy, dwz, hx, hy, hz)) return mask;
    float ox, oy, oz;
    bg_box_point(dwx, dwy, dwz, cs, sn, cp, sp, ox, oy, oz);
    BG_UNROLL for (int j = 0; j < BG_RAYS; ++j) {
        if (mask & (BG_UINT(1) << j)) continue;
        float dx, dy, dz;
        bg_box_ray(j, ct, st, cs, sn, cp, sp, dx, dy, dz);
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
// its door is a look decision, not a measurement. CPU-side only since
// docs/adr-012: no shader reads this header.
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

// WHAT AN EMISSIVE PIECE PUTS INTO ITS ROOM (ADR-010 decision 7, phase 6).
//
// A probe ray that hits an emissive piece comes back carrying that piece's
// radiance instead of nothing, so a lamp lights the room it is in with no
// entry in the light list and no shadow map. It is the SAME rays, the same
// occlusion and the same accumulation: a wall between the cell and the lamp
// blocks it exactly, because the lamp has to be the NEAREST box along the
// ray to be seen at all, which is why `bg_ray_t` now returns a distance
// where `bg_ray_hits` returned a bit.
//
// WHAT STAYS A LOCAL LIGHT, and the rule is the one the ADR gives: a small
// bright emitter -- a candle, a torch, a carried lantern -- is a few rays a
// probe and would be noise, so it keeps its own shadowed light and the
// probes carry only its bounce. This is for AREA emitters, whose radiance
// is what a cell's rays really sample: a lamp panel, a hearth, later a
// window with the daylight behind it.
//
// IT IS STORED WITH A DIRECTION, AND THE MEASUREMENT IS WHY. The first
// version of this was one mean radiance a cell, applied whichever way a
// surface faced, with an argument behind it: decision 3 had to give the
// SKY a direction because the sky is equally bright in every open
// direction, so only occlusion can tell one wall from another, where an
// emitter breaks a room's symmetry by POSITION and the field's own
// spatial falloff carries most of that for nothing. The argument is
// true as far as it goes and it is not worth what it leaves out.
// `--leak-test` measures the room's own surfaces against the
// cosine-weighted answer: a directionless payload is wrong by 81% of the
// mean, and that is WITH the normal bias, which carries some of the
// direction by itself (118% without it). A lamp that lights the wall it
// hangs on as much as the wall opposite is the complaint this whole ADR
// started from, said again in a smaller room.
//
// So a cell holds TWO things: the MEAN RADIANCE over its ray set (the
// sum of what each ray came back with, over BG_RAYS -- every ray is
// worth the same solid angle, the spiral being equal-area, so the mean
// is what it says it is), and the radiance-weighted MEAN DIRECTION those
// rays came from, which costs one more volume and no more rays. The
// direction is already in hand the moment a ray is cast; throwing it
// away was the whole of decision 3's complaint.
static const float kBgEmitMean = 1.0f / float(BG_RAYS);

// A FRAME'S SHARE OF THE EMISSIVE PASS, by thread group -- AND IT WAS
// MEASURED TO DO NOTHING, which makes three times in this layer and is
// worth more than the hour it cost. The fill's own interleave bought
// nothing twice (alternate cells, then alternate groups); this pass
// looked like the exception, because cutting its RAY work by letting
// cells with no emitter on any ray out early really did take one lamp
// from +0.88 ms a frame to +0.56. Skipping three groups in four on top
// of that bought 0.30 ms against 0.30.
//
// So what is left is the FIXED per-pass charge -- the dispatch, the
// group's own box filter, the writes -- exactly as it is for the fill,
// and that is the thing to attack if anyone ever needs to. Kept at 1,
// where the modulo folds away and the branch compiles out; the
// mechanism stays, because the measurement is the useful part.
#define BG_EMIT_STRIDE 1

// The solid angle the EMITTERS' ray set covers, and what one of its rays
// stands for. It is the whole sphere, so 4 pi: a lamp is as often below
// a surface as above it, which is the cap set's one disqualification for
// this job. The arithmetic checks out -- summing max(0, ray.y) over the
// set and scaling by kBgRaySr gives 3.1416, the kPi above exactly.
static const float kBgCapSr = 12.56637f;
static const float kBgRaySr = kBgCapSr / float(BG_RAYS);

// A gain on it, for the same reason `kBgDir` is one: how much of a room's
// light should come from a lamp is a look decision. CPU-side only since
// docs/adr-012; ADR-012 phase 3 is where a lamp lights a room again.
static const float kBgEmit = 1.0f;

// Mean radiance to the irradiance a surface takes from it, with no
// direction: kBgPi is the cosine-weighted integral of a uniform
// hemisphere, the convention every other ambient term in this engine
// already uses (lighting.hlsli multiplies kSkyMean by kPi). This is what
// the AIR in a room wants, which faces no way at all.
BG_FN float bg_emit_scale(float gain) { return kBgPi * gain; }

// THE DIRECTION IS PACKED AS m * 0.5 + 0.5, because the volume that
// holds it is R11G11B10 and a radiance format has no sign. It costs
// nothing: the map is affine, so a trilinear fetch of the packed value
// interpolates m itself, and 11-bit float round 0.5 is finer than a
// diffuse direction can be asked to be. A cell with no light in it
// stores m = 0, which reads as "from everywhere" and is the right thing
// to blend towards at the edge of a lamp's reach.
BG_FN float bg_emit_pack(float m) { return m * 0.5f + 0.5f; }
BG_FN float bg_emit_unpack(float v) { return v * 2.0f - 1.0f; }

// AND THE WEIGHT A SURFACE FACING `n` TAKES, which is the direction
// earning its channel. `m` is the radiance-weighted mean direction, at
// most a unit long: 1 when every ray that found light found it in one
// direction, 0 when the light arrives evenly from all round.
//
// It is the standard split and it is exact at both ends. Where |m| is 1
// the light is a point in direction m-hat, so the irradiance is the
// cap's whole solid angle times the cosine; where |m| is 0 it is the
// uniform hemisphere's kPi. In between they are mixed by |m|, which
// keeps the energy right whatever the spread -- averaged over every
// facing, both ends give kPi.
BG_FN float bg_emit_weight(float mx, float my, float mz, float nx, float ny, float nz) {
    const float len = BG_MIN(1.0f, BG_SQRT(mx * mx + my * my + mz * mz));
    if (len < 1.0e-4f) return kBgPi;
    const float d = (mx * nx + my * ny + mz * nz) / len;
    return kBgPi * (1.0f - len) + len * kBgCapSr * BG_MAX(0.0f, d);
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
