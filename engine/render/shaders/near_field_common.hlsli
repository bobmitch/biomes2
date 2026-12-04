// The near field's layout (near_field.h has the C++ side): a camera-centred
// volume of the terrain as it is NOW -- the field and the player's edits --
// for light that the heightfield GI cannot see, under the top surface.
//
// Occupancy: 128 x 64 x 128 voxels of 1 m (mips to 8 m), toroidal: world
// voxel w lives at storage w mod N, so the volume scrolls with the camera by
// refilling 8 m blocks rather than moving anything. Voxel w is the field AT
// the integer point w.
// Probes: 64 x 32 x 64 cells of 2 m, the same toroidal rule; probe P sits at
// world 2P + 1. Each is five float4: sky visibility as L1 SH (the
// heightfield's convention, hfgi_common.hlsli), bounce radiance R, G, B as
// L1 SH, and (valid, the offset its rays left from, xyz).
#ifndef ENGINE_NEAR_FIELD_COMMON_HLSLI
#define ENGINE_NEAR_FIELD_COMMON_HLSLI

static const int3 kNfDims = int3(128, 64, 128);
static const int3 kNfProbeDims = int3(64, 32, 64);
// 4 SH + meta + SIXTEEN of depth moments: the cascade's visibility term
// (below) at this level too, which is what a room bigger than the cascade's
// 16 m box rests on. 64 bins -- one per ray, the 8 x 8 map they are cast
// into -- as an f16 PAIR in a uint, four bins to a float4, so the payload
// is the same sixteen float4 the cascade spends on 32 bins at full float.
// 10.5 -> 44 MB.
static const int  kNfProbeFloat4s = 21;
static const int  kNfProbeDepth = 5;
// A ray that got out, and the clamp. The furthest a reader is from a probe
// it consults is the 27-neighbourhood's corner, under 3 m.
static const float kNfProbeDepthMax = 8.0f;
static const int  kNfMips = 5;

uint nf_pack_moments(float2 m) { return f32tof16(m.x) | (f32tof16(m.y) << 16); }
float2 nf_unpack_moments(uint u) { return float2(f16tof32(u & 0xFFFFu), f16tof32(u >> 16)); }
// Component `c` of a float4, by compares rather than by index: a vector
// indexed dynamically is the same trap as a local array indexed dynamically
// (CLAUDE.md), and three selects are cheaper than finding out.
float nf_comp(float4 v, uint c) {
    return c == 0u ? v.x : (c == 1u ? v.y : (c == 2u ? v.z : v.w));
}
// A bin's moments blended into what the slot held. The `keep <= 0` branch is
// not an optimisation: a slot that has never been written holds whatever was
// in the buffer, and lerp(new, NaN, 0) is NaN.
// A probe's moments towards `d`, filtered over the four bins round it. The
// buffer differs between the readers (SRV) and the trace (UAV), so the four
// float4 come in rather than the buffer.
float2 nf_probe_moments(float4 a, float4 b, float4 c, float4 e, uint4 bins, float4 w) {
    return w.x * nf_unpack_moments(asuint(nf_comp(a, bins.x & 3u))) +
           w.y * nf_unpack_moments(asuint(nf_comp(b, bins.y & 3u))) +
           w.z * nf_unpack_moments(asuint(nf_comp(c, bins.z & 3u))) +
           w.w * nf_unpack_moments(asuint(nf_comp(e, bins.w & 3u)));
}

float2 nf_blend_moment(float d, float old_bits, float keep) {
    const float2 nw = float2(d, d * d);
    if (keep <= 0.0f) return nw;
    return lerp(nw, nf_unpack_moments(asuint(old_bits)), keep);
}

// ADR-011 PHASE 3: THE 0.5 m ANALYTIC CASCADE (near_field.h kCas*). A third
// level under the 2 m probes, 32 x 24 x 32 cells of half a metre -- 16 x 12
// x 16 m round the camera, the room the player is in and the next one -- and
// the same toroidal rule: cascade probe P lives at storage P mod dims and
// stands at world (P + 0.5) * 0.5.
//
// It is ANALYTIC ONLY (ADR-011 decision 7): its 32 rays test the player's
// pieces and nothing else, and a ray that meets none takes the 2 m level's
// answer in its own direction. A terrain march at this pitch would be 1.57 M
// marching rays against the 786 k analytic ones it replaces, which at the
// measured 2.4x per ray is six times the cost of the thing being merged
// away. The payload is the 2 m probes': sky visibility and bounce R, G, B as
// L1 SH, then (valid, the offset its rays left from).
static const int3 kNfCasDims = int3(32, 24, 32);
// 4 SH + meta + SIXTEEN of depth moments (below): 21.
static const int  kNfCasFloat4s = 21;
static const float kNfCasCell = 0.5f;
static const uint kNfCasCount = 32u * 24u * 32u;

// THE VISIBILITY TERM, which is the thing that separates a probe lattice
// from a probe lattice that leaks (Majercik et al., "Dynamic Diffuse Global
// Illumination with Ray-Traced Irradiance Fields", JCGT 2019, section 4).
//
// A reader on a surface brackets eight probes half a metre apart. At a
// CONCAVE JUNCTION -- where a wall meets a floor -- some of that bracket is
// on the far side of the wall, in daylight, and no facing weight can reject
// it: a probe outside the wall is BEHIND a wall's plane but BESIDE a
// floor's. That is exactly the bright seam this level drew along every
// junction in a sealed room, 7% of the frame at daylight exposure.
//
// So a probe stores, per ray bin, the mean distance it saw and the mean of
// its square -- which costs no rays, because the distance is what the box
// test already returns and was being thrown away. The reader asks the probe
// how far it can see TOWARDS THE SHADED POINT and compares: a probe whose
// wall is nearer than the point is behind that wall and is dropped. The
// variance makes it a soft test rather than a cliff, which is what keeps it
// stable under a 32-ray estimate.
static const int kNfCasDepth = 5;          // float4 index where the moments start
// A miss, and the clamp. The bracket is never more than about a metre
// across, so anything past a few metres is "far enough" and storing it
// faithfully would only cost precision where it is not read.
static const float kNfCasDepthMax = 4.0f;

// Bin b's (mean r, mean r^2), from the float4 that holds it: two bins to a
// float4, so bin b lives at kNfCasDepth + (b >> 1), low half then high.
float2 nf_cas_moments(float4 packed, uint bin) { return (bin & 1u) != 0u ? packed.zw : packed.xy; }

// THE INVERSE OF nf_oct_dec (near_field.hlsl), which the depth lookup needs
// and nothing else ever did. Clarberg's equal-area octahedral map: r^2 is
// 1 - |y| by construction, the azimuth is linear in the diagonal
// coordinate, and the sign bits pick the quadrant and the hemisphere.
float2 nf_oct_enc(float3 d) {
    const float3 u = normalize(d);
    const float r = sqrt(max(1.0f - abs(u.y), 0.0f));
    // [0, pi/2]; the pole has no azimuth and lands at a cell corner either way.
    const float phi = atan2(abs(u.z), max(abs(u.x), 1e-9f));
    const float t = r * (phi * (4.0f / 3.14159265f) - 1.0f);
    const float s = 1.0f - (u.y >= 0.0f ? 1.0f : -1.0f) * (1.0f - r);
    const float ax = 0.5f * (s - t), ay = 0.5f * (s + t);
    const float2 p = float2(u.x >= 0.0f ? ax : -ax, u.z >= 0.0f ? ay : -ay);
    return saturate(p * 0.5f + 0.5f);
}

// The 2 m level's own map is 8 x 8 -- one bin per ray, 64 of them, about a
// 28 degree cone each where the cascade's 32 are 45. Nearest bin, not the
// cascade's bilinear four: the sawtooth that forced filtering there is a
// half-metre lattice drawing a half-metre pattern, and at 2 m the bracket
// is coarse enough that a bin boundary is nowhere near the dominant
// frequency. Measured both ways below.
uint nf_probe_bin(float3 d) {
    const float2 uv = nf_oct_enc(d);
    return min(uint(uv.y * 8.0f), 7u) * 8u + min(uint(uv.x * 8.0f), 7u);
}

// ...AND IT NEEDS FILTERING AFTER ALL. The nearest bin was tried on the
// argument that a 2 m bracket is too coarse for a 28-degree bin boundary to
// be the dominant frequency. It is not: a sealed hall's CEILING came out
// patterned with stars and diamonds, which is the cascade's sawtooth in two
// dimensions -- a ceiling is where the direction from a point to the eight
// probes round it sweeps most of the map. Four bins and a lerp, as the
// cascade does it.
void nf_probe_bins(float3 d, out uint4 bins, out float4 w) {
    const float2 uv = nf_oct_enc(d) * 8.0f - 0.5f;
    const float2 f = floor(uv), t = uv - f;
    const int2 x = clamp(int2(int(f.x), int(f.x) + 1), 0, 7);
    const int2 y = clamp(int2(int(f.y), int(f.y) + 1), 0, 7);
    bins = uint4(uint(y.x * 8 + x.x), uint(y.x * 8 + x.y), uint(y.y * 8 + x.x), uint(y.y * 8 + x.y));
    w = float4((1.0f - t.x) * (1.0f - t.y), t.x * (1.0f - t.y), (1.0f - t.x) * t.y, t.x * t.y);
}

// Which of the 32 bins a direction falls in, laid out as the trace lays its
// rays out: 8 across, 4 down, bin = y * 8 + x.
uint nf_cas_bin(float3 d) {
    const float2 uv = nf_oct_enc(d);
    return min(uint(uv.y * 4.0f), 3u) * 8u + min(uint(uv.x * 8.0f), 7u);
}

// THE FOUR BINS ROUND A DIRECTION, and their bilinear weights. The nearest
// bin alone is not enough and the picture says so: a bin is 45 degrees
// across, so along a wall/floor junction the direction from the shaded point
// to a probe crosses a bin boundary every half metre, one side of it saying
// "a wall at 0.1 m" and the other "open, 4 m". That is a hard switch, and it
// drew the seam back as a SAWTOOTH at the probe pitch. DDGI filters its
// depth octahedral map for exactly this reason (it stores one with a border
// and samples it bilinearly); four loads and a lerp is the same thing on a
// structured buffer. The clamp at the edges is not the proper octahedral
// wrap -- it folds across the seam rather than round it -- which costs
// accuracy only for directions within half a bin of the map's border, where
// the two bins are nearly the same direction anyway.
void nf_cas_bins(float3 d, out uint4 bins, out float4 w) {
    const float2 uv = nf_oct_enc(d) * float2(8.0f, 4.0f) - 0.5f;
    const float2 f = floor(uv), t = uv - f;
    const int2 x = clamp(int2(int(f.x), int(f.x) + 1), 0, 7);
    const int2 y = clamp(int2(int(f.y), int(f.y) + 1), 0, 3);
    bins = uint4(uint(y.x * 8 + x.x), uint(y.x * 8 + x.y), uint(y.y * 8 + x.x), uint(y.y * 8 + x.y));
    w = float4((1.0f - t.x) * (1.0f - t.y), t.x * (1.0f - t.y), (1.0f - t.x) * t.y, t.x * t.y);
}

// Chebyshev's inequality on (mean, mean of squares): the share of the
// probe's own rays in this direction that reached at least `dist`. One where
// the probe sees past the point, falling off over the spread of what it saw.
// CUBED, as DDGI does, to pull the shoulder in -- without it a probe just
// behind a wall keeps a tenth of its weight, which on daylight against a
// dark room is the whole seam again.
// A BIN THAT STRADDLES A DEPTH DISCONTINUITY LIES ABOUT ITS MEAN, and at
// 45 degrees across every bin at a junction does. Half its rays hit the
// wall at 0.1 m and half carry on to 4, so the MEAN reads 2 m, the shaded
// point is 0.4 m away, `dist <= m.x` passes it in full, and a daylight
// probe on the far side of the wall is kept at full weight. That is what
// drew the broad part of the seam. The spread is the tell -- such a bin has
// an enormous variance -- so the comparison is against a mean pulled
// `kCasDepthSigma` standard deviations DOWN: a bin that agrees with itself
// is unchanged, and one that does not is treated as the near thing it
// partly saw.
static const float kCasDepthSigma = 2.0f;

float nf_cas_visibility(float2 m, float dist) {
    const float var = max(m.y - m.x * m.x, 0.0f);
    const float mu = m.x - kCasDepthSigma * sqrt(var);
    if (dist <= mu) return 1.0f;
    const float dd = dist - mu;
    const float c = var / (var + dd * dd);
    return saturate(c * c * c);
}

uint nf_cas_index(int3 p) {
    const int3 s = ((p % kNfCasDims) + kNfCasDims) % kNfCasDims;
    return uint((s.z * kNfCasDims.y + s.y) * kNfCasDims.x + s.x);
}
float3 nf_cas_centre(int3 p) { return (float3(p) + 0.5f) * kNfCasCell; }

// cs_nf_vis packs which of the 27 probes round a voxel it can see into bits
// 0..26. A clear bit says only that the probe is of no use HERE, and two
// very different facts reach it that way: rock between the two (the honest
// dark of a tunnel), and no probe placed there at all -- every candidate
// buried in rock, so there was nothing to ask. Bit 27 separates them: set
// when at least one of the 27 was PLACED, whether or not it is visible. The
// reader paints zero light only for the first; for the second it says it
// does not know, and the caller keeps its own rule for open air.
static const uint kNfVisPlaced = 1u << 27;

int3 nf_wrap(int3 w, int3 n) {
    return ((w % n) + n) % n;
}

uint nf_probe_index(int3 p) {
    const int3 s = nf_wrap(p, kNfProbeDims);
    return uint((s.z * kNfProbeDims.y + s.y) * kNfProbeDims.x + s.x);
}

#endif
