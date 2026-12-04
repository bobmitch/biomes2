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
