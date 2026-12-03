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
static const int  kNfProbeFloat4s = 5;
static const int  kNfMips = 5;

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
static const int  kNfCasFloat4s = 5;
static const float kNfCasCell = 0.5f;
static const uint kNfCasCount = 32u * 24u * 32u;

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
