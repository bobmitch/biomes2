// ---------------------------------------------------------------------------
// The near field's update (near_field.h): light under the top surface.
//
//   cs_nf_fill   an 8 m block of the occupancy volume's density, from the
//                field at 1 m (the GPU's real_terrain_density, as the mesher
//                evaluates it), for each block that scrolled in or was dug.
//   cs_nf_edits  the player's edits over those blocks, scattered from the
//                CPU (absolute values at the 1 m points, invariant 5).
//   cs_nf_occ    occupancy from density, a 1 m ramp across the surface.
//   cs_nf_mip    occupancy mips to 16 m (the rays skip empty space by them).
//   cs_nf_coarse the COARSE level: per 8 m block, a probe placed in its
//                covered air, 256 rays into 64 equal-area octahedral bins,
//                counted from kNfSplit (6 m) to 48 m.
//   cs_nf_probe  the fine level: per 2 m probe, 64 rays, one a bin, marched
//                through the occupancy at 1 m until they rise above the
//                heightfield GI's top surface -- out in the open, where its
//                maps say what light is there -- or meet rock, or get
//                kNfSplit clear, where they take the coarse level's bin
//                (nf_merge). L1 SH, the heightfield's own convention,
//                blended over updates as DDGI's probes are.
//
// The two levels are Split Radiance Cascades' idea (docs/2607.20384v2.pdf)
// on this volume: a coarser level with more directions covering the longer
// interval, merged into the finer. Not its hash map, its screen-space ray
// split or its hardware rays.
//
// A ray that meets rock carries what that wall sends back (nf_hit): the
// sun on it through the cascades and the clouds, for a fine hit every local
// light on it through its own shadow, and the probes round it -- every
// further bounce, a frame at a time -- times the wall's albedo over pi.
// Deep and unlit is still dark: nothing there to send anything. Glowing
// things are meant to be local lights (an algae pool is a few dim
// unshadowed ones), so they reach the walls and the bounce the same way a
// torch does.
// ---------------------------------------------------------------------------
#include "engine/field/real_field.hlsl"
#include "engine/render/shaders/shadow.hlsli"
#include "engine/render/shaders/lighting.hlsli"
#include "engine/render/shaders/local_lights.hlsli"
#include "engine/render/shaders/near_field_common.hlsli"
Texture2D<float> g_cloud_shadow : register(t60);   // clouds.hlsl cs_shadow, last frame's
#include "engine/render/shaders/cloud_shadow.hlsli"

cbuffer NfConstants : register(b0) {
    int4 nf_origin;    // the volume's min world voxel (a multiple of 8); w unused
    uint nf_edits;     // entries in g_edits
    uint nf_probes;    // entries in g_probe_list
    float nf_keep_box;   // a frame's blend at the fine memory (near_field.h Schedule): a still's base, a probe traced from the CPU's list
    float nf_far_lights; // 1: local lights at far hits too (BIOMES_NF_NOFARLIGHTS: 0)
    float4 nf_rot0, nf_rot1, nf_rot2;   // unused since the rays are octahedral bins (the layout keeps them)
    float4 nf_cloud;                    // the clouds' shadow map: centre x, z, half extent (0: none), base
    uint   nf_lights;                   // local lights to light a near hit with (the frame's first, most important)
    uint   nf_coarse;                   // entries in g_coarse_list
    float  nf_keep_coarse;              // the coarse level's blend over history
    float  nf_keep_light;               // probes a moving or new light reaches (the list's bit 29)
    uint   nf_seed;                     // this update's jitter of the coarse rays
    uint   nf_dbg;                      // BIOMES_NF_DBG (near_field.cpp record)
    uint   nf_gate;                     // 1: probes in sealed air with no light near do not trace (BIOMES_NF_NOGATE: 0)
    uint   nf_settle;                   // a still: its updates before this frame's (iteration nf_level adds); ~0 in play
    // The live pass (play): every probe under cover traced every frame.
    // Blends for one frame (fine, a fast light's, coarse); then the fast
    // lights (x, y, z, reach^2).
    float4 nf_live;                     // keep fine, keep by a fast light, keep coarse, the coarse rays' reach (m; 0: 48)
    uint4  nf_live2;                    // fast lights, plans so far, the fine and coarse strides (frames)
    float4 nf_fast[8];
    float4 nf_sky;                      // the sky access (sky_access.h): x 1 / L (sky_falloff, m), y the reach (m); z 1: the FINE rays on an R2 sequence over updates (BIOMES_NF_FINE_HASH: 0, a fresh hash); w 1 / the cascade's memory in 2 m-level memories (BIOMES_NF_CAS_MEM)
    float4 nf_dist;                     // A3: x sphere trace the march, y the distance cap (m), z -, w -
    float4 nf_piece;                    // ADR-011 phase 1: x occluders, y the gate's radius (m)
    // ADR-011 phase 3: the 0.5 m cascade. xyz its origin (its own min probe
    // index, in half-metre units); w 0 off, 1 on, 2 on and every probe
    // fresh (a teleport, a load, a jump of the light). Its gate's radius is
    // nf_piece.w.
    int4 nf_cas_org;
};
// A dug wall's albedo: soil and rock, a little warm. The terrain's own
// material per biome would be better (gaps.md); this is its mean.
static const float3 kNfWallAlbedo = float3(0.26f, 0.23f, 0.20f);
// 64 rays an update, and history kept in SECONDS by how often a probe is
// traced (the blends come from the CPU, near_field.h Schedule). 32 rays and
// 0.85 everywhere made the probes round the camera DANCE wherever the sky
// came in through a small opening (a stairwell 10 m down): a few of 32 rays
// find it, a different few each update.
static const int   kNfRays = 64;
// The two levels (near_field.h): the fine probes trace 0-kNfSplit, the
// coarse ones kNfSplit-48 m into 8 x 8 octahedral bins, four rays a bin.
static const float kNfSplit = 6.0f;
static const int3  kNfCoarseDims = int3(16, 8, 16);
static const uint  kNfCoarse = 2048u;
static const int   kNfCoarseRays = 256;
// A fine ray that gets past kNfSplit with no coarse probe to take (none
// placed near, or none it can see) marches on itself, and only there is the
// sun at its hit faded out over this ray length: the pulse a far sunlit
// sliver made before the coarse level (nf_hit).
static const float kNfSunNear = 4.0f, kNfSunFar = 12.0f;
static const float kNfCoarseSunFar = 24.0f;
// A local light at a near hit is never nearer than this: the inverse square
// at a flame a few centimetres from the rock lit a probe tenfold.
static const float kNfLightNear = 0.5f;
// Past kNfSplit (the coarse level's hits, and a fine ray that found no coarse
// probe) a hit stands for the patch of wall the ray's share of the sphere
// covers there -- 4 pi / rays steradians, a disc t sqrt(1 / (rays / 4)) in
// radius -- so the light is held that far off: a fire's pool seen 30 m away
// is its mean over the patch, not the inverse square at the one point a ray
// happened to strike beside the flame. Unheld, one ray in 64 catching that
// point lit its probe tenfold, as the sun's patches did (kNfCoarseSunFar).
static const float kNfFootFine = 0.25f;     // 64 rays
static const float kNfFootCoarse = 0.125f;  // 256 rays
cbuffer NfLevel : register(b3) { uint nf_level; };

StructuredBuffer<int4>   g_blocks     : register(t2);   // world block (8 m units) to fill
StructuredBuffer<float4> g_edits      : register(t3);   // x: storage index (bits), y: density
StructuredBuffer<uint>   g_probe_list : register(t4);   // probe storage indices to update
StructuredBuffer<uint>   g_coarse_list : register(t5);  // coarse probe (block) storage indices to update
// Sky access (sky_access.h): per entry, a world block (8 m units, 3 ints),
// a flag, and 128 words, a byte per 1 m voxel (x + 8 y + 64 z): the path
// through air to the open sky in metres, 255 none within the reach. Flag 1:
// not answered yet (the flood runs on its own thread): every air voxel under
// the top surface counts as having none until its answer comes -- dark,
// never a leak.
StructuredBuffer<uint>   g_marks      : register(t6);
// ---------------------------------------------------------------------------
// ADR-011 PHASE 1: THE PLAYER'S PIECES, TESTED ANALYTICALLY, AS A
// MEASUREMENT. Three float4 a box, exactly as BuildField gathered them this
// frame (centre and cos(yaw), the half extents and sin(yaw), the pitch) --
// the same list, so the two systems cannot be compared over different
// pieces. The arithmetic is build_gi.h's, which shadow.hlsli has already
// brought in.
//
// NOTHING DOWNSTREAM READS THE ANSWER. The build field is still the thing
// the lit shaders ask about a building; this exists to count what the merge
// would cost -- how many probes start tracing, and what the trace then
// takes -- before any of it is deleted. BIOMES_NF_PIECES=<metres> switches
// it on and sets the gate's radius.
StructuredBuffer<float4> g_pieces     : register(t9);
// FOUR float4 a box: (centre, cos yaw), (half extents, sin yaw), (cos, sin
// of the pitch a roof has), and -- since ADR-011 phase 4 took the
// building's own volume away -- (what it GIVES OFF, linear nits). An
// emitter is an ordinary occluder; a ray that ends on one simply comes
// back carrying this as well as what it reflects.
static const int kNfPieceF4 = 4;
static const uint kNfMarkWords = 132u;
// Those distances, per voxel (0 where a fill left no answer: open).
RWTexture3D<uint>        u_sky        : register(u22);
// The probe visibility volume (hfgi.hlsli nf_sample): per 1 m voxel v, a bit
// per probe P = floor(v / 2) + d, d in {-1, 0, 1}^3, bit (dx+1) + 3 (dy+1) +
// 9 (dz+1), set when a reader there sees that probe. Every 2 m cell a reader
// within half a metre of v can fall in has its eight probes among those 27.
// And the blocks to compute it for (8 m units).
RWTexture3D<uint>        u_vis        : register(u21);
StructuredBuffer<int4>   g_vis_blocks : register(t7);
// ---------------------------------------------------------------------------
// A DISTANCE TRANSFORM OVER THE OCCUPANCY (the lighting work order's A3).
// OFF BY DEFAULT and not shipped: it exists to cost what sphere tracing the
// march would need, and the volumes are not even allocated unless
// BIOMES_NF_DIST asks for them.
//
// THE VOLUME IS TOROIDAL IN INDEX SPACE AND NOT IN THE WORLD. Index i holds
// world voxel i + k N, so two index-adjacent voxels at the seam are 128 m
// apart on the ground, and a flood that wrapped would carry a distance
// straight across the world. So the flood works in coordinates RELATIVE TO
// THE ORIGIN, where the seam is simply the box's own face, and `nf_wrap`
// turns one back into an index only to touch memory.
//
// Jump flood (Rong and Tan 2006): each voxel keeps the nearest SURFACE
// voxel found so far and offers it to neighbours at 2^k, halving k. Seven
// steps from 64 reach the whole volume; starting lower caps the distance
// and costs fewer passes, which is what a march actually wants.
RWTexture3D<uint>        u_seed_a     : register(u23);
RWTexture3D<uint>        u_seed_b     : register(u24);
RWTexture3D<float>       u_dist       : register(u25);
static const uint kNfNoSeed = 0xffffffffu;
// A relative coordinate in 20 bits: 7 for x and z (0..127), 6 for y (0..63).
uint nf_seed_pack(int3 r) { return uint(r.x) | (uint(r.y) << 7) | (uint(r.z) << 13); }
int3 nf_seed_unpack(uint s) {
    return int3(int(s & 127u), int((s >> 7) & 63u), int((s >> 13) & 127u));
}

RWTexture3D<float>       u_density    : register(u0);
RWTexture3D<float>       u_occ[5]     : register(u1);   // mips 0..4 (u1..u5)
RWStructuredBuffer<float4> u_probes   : register(u6);
RWTexture2D<float>       u_top        : register(u7);   // per 1 m column, the topmost rock's surface
RWStructuredBuffer<float4> u_coarse   : register(u8);   // the coarse level (near_field.h kCoarseFloat4s)
// The live lists (near_field.h kAux*): per probe its mode (0 unknown, 1 a
// copy of the heightfield, 2 off, 3 traced); the fine and coarse lists; their
// counts. And the live passes' dispatch arguments.
RWStructuredBuffer<uint> u_aux        : register(u9);
RWStructuredBuffer<uint> u_args       : register(u10);
// ADR-011 phase 3: the 0.5 m cascade (kNfCasFloat4s a probe) and its own
// bookkeeping -- the live list, two counts, and the world index each
// storage slot HOLDS, which is how a probe that scrolled in is noticed
// without the CPU keeping a second copy of the lattice.
RWStructuredBuffer<float4> u_cas      : register(u26);
RWStructuredBuffer<uint>   u_cas_aux  : register(u27);
static const uint kNfCasList = 0u;                 // [0 .. kNfCasCount)
static const uint kNfCasBuild = kNfCasCount;       // the count being built
static const uint kNfCasFrozen = kNfCasCount + 1u; // what the trace reads
static const uint kNfCasHeld = kNfCasCount + 4u;   // one world id a slot
static const int kNfCasRays = 32;
static const uint kNfProbes = 131072u;
static const uint kAuxFine = kNfProbes, kAuxCoarse = 2u * kNfProbes, kAuxCounts = 2u * kNfProbes + 2048u;
// The lists' two counts, in one of two slots by the plan's parity: the args
// kernel zeroes the other for the next frame, which saves a dispatch.
uint nf_count_slot() { return kAuxCounts + 2u * (nf_live2.y & 1u); }
// The mode word: bit 2, traced fresh (an edit or a scroll), set by the
// classify pass, cleared by the trace.
static const uint kNfModeFresh = 4u;
// Bit 3: a probe that would trace, GATED -- in sealed air with no light near
// (nf_gated) -- and held dark instead. cs_nf_live checks it every frame.
static const uint kNfModeGated = 8u;
// At most this many fine probes a frame in the live pass; past it the list
// is walked in turns and each probe's blend covers its interval.
static const uint kNfLiveMax = 8192u;

// The live lists are traced in turns, stride frames for the whole of each
// (nf_live2.z fine, .w coarse): this frame's share of a list of n, and the
// frames each probe's blend covers. Past kNfLiveMax a frame, longer turns.
void nf_live_share(uint n, uint stride, uint cap, out uint start, out uint count, out uint interval) {
    const uint turns = max(stride, (n + cap - 1u) / cap);
    const uint chunk = (n + turns - 1u) / turns;
    start = min((nf_live2.y % turns) * chunk, n);
    count = min(chunk, n - start);
    interval = turns;
}
SamplerState             g_nf_wrap    : register(s6);   // toroidal: wraps

uint nf_coarse_index(int3 b) {
    const int3 s = nf_wrap(b, kNfCoarseDims);
    return uint((s.z * kNfCoarseDims.y + s.y) * kNfCoarseDims.x + s.x);
}

[numthreads(8, 8, 8)]
void cs_nf_fill(uint3 g : SV_GroupID, uint3 t : SV_GroupThreadID) {
    const int3 w = g_blocks[g.x].xyz * 8 + int3(t);
    u_density[nf_wrap(w, kNfDims)] = real_terrain_density(float(w.x), float(w.y), float(w.z), 1.0f);
    u_sky[nf_wrap(w, kNfDims)] = 0u;   // open, until the flood says otherwise (cs_nf_mark)
    // The block's probes are off until traced again (the plan queues them).
    // The volume is toroidal: a slot that scrolls in still held a probe from
    // the far side -- daylight from the surface, say -- and a neighbour's hit
    // read it through nf_hit_irradiance and passed it round the bounce loop.
    // Walking into a tunnel, its darkest tenth drained from 0.2 to 0.02 nits
    // over half a minute: a slow "eye opening" that was the probes.
    if (all((t & 1u) == 0u)) {
        const uint o4 = nf_probe_index(w / 2) * uint(kNfProbeFloat4s);
        [unroll] for (int z = 0; z < 5; ++z) u_probes[o4 + uint(z)] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        u_aux[nf_probe_index(w / 2)] = 0u;   // unknown: off the live list until traced again
    }
    // And the block's coarse probe is unplaced: traced again, from nothing.
    if (all(t == 0u)) u_coarse[nf_coarse_index(g_blocks[g.x].xyz)] = float4(0.0f, 0.0f, 0.0f, 0.0f);
}

[numthreads(64, 1, 1)]
void cs_nf_edits(uint3 id : SV_DispatchThreadID) {
    if (id.x >= nf_edits) return;
    const float4 e = g_edits[id.x];
    const uint i = asuint(e.x);
    const int3 s = int3(i % uint(kNfDims.x), (i / uint(kNfDims.x)) % uint(kNfDims.y),
                        i / uint(kNfDims.x * kNfDims.y));
    u_density[s] = e.y;
}

// (Step 1 kept sealed air in the density volume less a bias; the distances
// have their own volume now, and this leaves density as it was.)
float nf_unseal(float d) { return d; }

// After the fill, the edits and the top map: each listed block's distances.
[numthreads(8, 8, 8)]
void cs_nf_mark(uint3 g : SV_GroupID, uint3 t : SV_GroupThreadID) {
    const uint e = g.x * kNfMarkWords;
    const int3 w = int3(int(g_marks[e]), int(g_marks[e + 1u]), int(g_marks[e + 2u])) * 8 + int3(t);
    const uint idx = t.x + 8u * t.y + 64u * t.z;
    uint d = (g_marks[e + 4u + (idx >> 2)] >> ((idx & 3u) * 8u)) & 255u;
    // Not answered yet: none under the top map (written this frame,
    // cs_nf_top -- only a block filled this frame is ever listed so).
    if (g_marks[e + 3u] != 0u) d = float(w.y) < u_top[nf_wrap(int3(w.x, 0, w.z), kNfDims).xz] - 0.5f ? 255u : 0u;
    u_sky[nf_wrap(w, kNfDims)] = d;
}

// The visibility volume. The reader marched from its point to each of its
// eight probes every half metre (nf_clear) -- up to ~50 occupancy loads a
// pixel, which was the whole of its cost: 0.66 ms of a 3.2 ms terrain pass
// at 1440p on a screen of cave wall. The same march, once per voxel and
// probe, here, for the blocks filled this frame and the blocks round them
// (a march reaches ~3.5 m, a probe's placement 0.9 m).
//
// From the voxel's point, not the pixel's: a reader 0.4 m off the surface
// rounds to a voxel in rock as often as not, so a voxel in rock may climb
// up to a metre out of it before the line must stay clear. The probe stands
// where nf_probe_mode puts it: its point, or 0.9 m out of rock along an
// axis; nowhere (no bit) if it is switched off.
bool nf_vis_place(int3 P, out float3 pc) {
    const float3 c = float3(P * 2 + 1);
    pc = c;
    if (u_occ[0][nf_wrap(P * 2 + 1, kNfDims)] <= 0.5f) return true;
    static const float3 kTry[6] = {float3(0, 0.9f, 0), float3(0.9f, 0, 0), float3(-0.9f, 0, 0),
                                   float3(0, 0, 0.9f), float3(0, 0, -0.9f), float3(0, -0.9f, 0)};
    [loop] for (int q = 0; q < 6; ++q) {
        if (u_occ[0][nf_wrap(int3(floor(c + kTry[q] + 0.5f)), kNfDims)] < 0.5f) { pc = c + kTry[q]; return true; }
    }
    return false;
}

float nf_piece_t(float3 o, float3 d, out float3 pn, out float3 pe);   // below
bool nf_piece_near_r(float3 c, float r);                              // below

// A PIECE ACROSS THE LINE BLOCKS IT TOO (2026-12-03). Everything below
// marches `u_occ`, and by ADR-011 decision 6 the player's pieces are not in
// it -- so a probe standing OUTSIDE a room was visible to every reader
// inside it, through the wall, and a room took its ambient from the daylight
// on the other side of its own boards. The facing weight cannot stand in for
// this: a probe outside the wall is behind a WALL's plane and beside a
// FLOOR's or a CEILING's, so it arrives at a third of full weight on exactly
// the surfaces a room is mostly made of. One box sweep says it exactly, and
// it is paid here -- once per voxel and probe, on the blocks filled -- rather
// than per pixel, which is the whole reason this volume exists.
// A TEST OF ITS OWN, not nf_piece_t with the answer thrown away, and the
// reason is the REJECT. nf_piece_t's is a sphere of kBgReach (14 m) about
// the ray's origin, because its ray really does run that far; the segments
// here are two or three metres, so that sphere rejects almost nothing in a
// building and almost every box is intersected in full. Written against the
// SEGMENT's own midpoint and half length it is one dot product for nearly
// all of them: a 204-piece two-storey hall went from +1.4 ms a frame at
// 720p to within noise of not testing pieces at all.
bool nf_piece_blocks(float3 a, float3 b) {
    const int n = int(nf_piece.x);
    if (n <= 0) return false;
    const float3 v = b - a;
    const float len = length(v);
    if (len <= 1e-4f) return false;
    const float3 d = v * rcp(len);
    const float3 mid = a + v * 0.5f;
    const float half_len = len * 0.5f;
    [loop] for (int i = 0; i < n; ++i) {
        const float4 bc = g_pieces[kNfPieceF4 * i];
        const float4 bh = g_pieces[kNfPieceF4 * i + 1];
        const float4 br = g_pieces[kNfPieceF4 * i + 2];
        const float3 dm = bc.xyz - mid;
        // sqrt(3) x the largest half extent bounds the box's own radius
        // whatever way it is turned, as bg_box_in_reach's does.
        const float rr = half_len + 1.733f * max(max(bh.x, bh.y), bh.z);
        if (dot(dm, dm) > rr * rr) continue;
        const float3 dw = a - bc.xyz;
        float ox, oy, oz;
        bg_box_point(dw.x, dw.y, dw.z, bc.w, bh.w, br.x, br.y, ox, oy, oz);
        float dx, dy, dz;
        bg_dir_in_box(d.x, d.y, d.z, bc.w, bh.w, br.x, br.y, dx, dy, dz);
        const float t = bg_ray_t(ox, oy, oz, dx, dy, dz, bh.x, bh.y, bh.z);
        if (t < len - 0.04f) return true;
    }
    return false;
}

bool nf_piece_clear(float3 a, float3 b) { return !nf_piece_blocks(a, b); }

bool nf_vis_clear(float3 a, float3 b, bool a_rock) {
    const float3 v = b - a;
    const float len = length(v);
    const int n = max(int(ceil(len * 2.0f)), 1);
    bool climbing = a_rock;
    [loop] for (int i = 1; i <= n; ++i) {
        const float s = float(i) / float(n + 1);
        const bool rock = u_occ[0][nf_wrap(int3(floor(a + v * s + 0.5f)), kNfDims)] > 0.5f;
        if (!rock) { climbing = false; continue; }
        if (climbing && len * s <= 1.0f) continue;
        return false;
    }
    if (!(!climbing || len <= 1.0f)) return false;
    return nf_piece_clear(a, b);
}

[numthreads(8, 8, 8)]
void cs_nf_vis(uint3 g : SV_GroupID, uint3 t : SV_GroupThreadID) {
    const int3 w = g_vis_blocks[g.x].xyz * 8 + int3(t);
    const float3 a = float3(w);
    const bool a_rock = u_occ[0][nf_wrap(w, kNfDims)] > 0.5f;
    // Voxels no reader rounds to: rock with rock all round it (a reader is
    // in air, 0.4 m off a surface), and air 3 m over its column's top
    // surface (readers there take the heightfield). Most of a block that
    // scrolls in is one or the other; walking in the open paid ~0.05 ms a
    // frame for marching them.
    if (a_rock) {
        bool buried = true;
        [loop] for (uint n = 0u; n < 27u && buried; ++n) {
            const int3 d = int3(int(n % 3u), int((n / 3u) % 3u), int(n / 9u)) - 1;
            if (u_occ[0][nf_wrap(w + d, kNfDims)] <= 0.5f) buried = false;
        }
        if (buried) { u_vis[nf_wrap(w, kNfDims)] = 0u; return; }
    } else if (float(w.y) > u_top[nf_wrap(int3(w.x, 0, w.z), kNfDims).xz] + 3.0f &&
               !nf_piece_near_r(a, 4.0f)) {
        // "Air 3 m over its column's top surface: readers there take the
        // heightfield" stopped being true the day a BUILDING became a reason
        // to read the probes (ADR-011 phase 4). Granting all 27 unmarched is
        // right over a meadow and wrong under a roof -- the ceiling of any
        // room whose floor is a storey up, and the upper half of every wall,
        // took every probe above the roof with no line of sight tested at
        // all, which is why a sealed hall's ceiling was the brightest thing
        // in it. Four metres is the probe neighbourhood this mask describes
        // (a probe up to 2 m away, placed up to 0.9 m off its lattice point,
        // read from up to a metre inside the voxel).
        u_vis[nf_wrap(w, kNfDims)] = 0x7FFFFFFu | kNfVisPlaced;
        return;
    }
    const int3 pc0 = w >> 1;   // arithmetic: floor(w / 2)
    uint mask = 0u;
    [loop] for (uint b = 0u; b < 27u; ++b) {
        const int3 d = int3(int(b % 3u), int((b / 3u) % 3u), int(b / 9u)) - 1;
        float3 pc;
        if (!nf_vis_place(pc0 + d, pc)) continue;
        // It exists, whether or not this voxel can see it: a reader with no
        // probe at all round it must not be told the answer is darkness.
        mask |= kNfVisPlaced;
        if (nf_vis_clear(a, pc, a_rock)) mask |= 1u << b;
    }
    u_vis[nf_wrap(w, kNfDims)] = mask;
}

[numthreads(8, 8, 8)]
void cs_nf_occ(uint3 id : SV_DispatchThreadID) {
    // Density is about metres to the surface, positive in rock: occupancy
    // ramps across the metre round it, so a cone sees a surface inside a
    // voxel rather than a step at its edge.
    u_occ[0][id] = saturate(0.5f + u_density[id]);
}

[numthreads(4, 4, 4)]
void cs_nf_mip(uint3 id : SV_DispatchThreadID) {
    const int3 n = kNfDims >> int(nf_level);
    if (any(int3(id) >= n)) return;
    float s = 0.0f;
    [unroll] for (uint c = 0; c < 8u; ++c) s += u_occ[nf_level - 1u][id * 2u + uint3(c & 1u, (c >> 1) & 1u, c >> 2)];
    u_occ[nf_level][id] = s * 0.125f;
}

// The real top surface, per 1 m column: the first rock from the volume's top
// down, its surface found by the density's crossing. The readers decide
// "under cover" by it: the heightfield's 2 m map keeps the HIGHEST point of
// each texel, so ordinary bumpy ground sits up to a metre and a half under
// it, and testing that ground for a roof cost the terrain 0.3 ms at 1440p.
[numthreads(8, 8, 1)]
void cs_nf_top(uint3 id : SV_DispatchThreadID) {
    const int3 o = nf_origin.xyz;
    float top = -1.0e9f;
    float above = -1.0f;
    [loop] for (int y = kNfDims.y - 1; y >= 0; --y) {
        const int3 sw = nf_wrap(int3(int(id.x) - o.x, 0, int(id.y) - o.z), kNfDims);
        const int3 w = int3(o.x + sw.x, o.y + y, o.z + sw.z);
        const float d = u_density[nf_wrap(w, kNfDims)];
        if (d > 0.0f) {
            // Rock at the volume's top: buried deeper than it reaches.
            top = y == kNfDims.y - 1 ? float(w.y) + 1.0f : float(w.y) + d / max(d - above, 1e-4f);
            break;
        }
        above = nf_unseal(d);
    }
    u_top[id.xy] = top;
}

// --- probes -----------------------------------------------------------------

bool nf_inside(float3 wp) {
    const float3 rel = wp - float3(nf_origin.xyz);
    return all(rel >= 0.5f) && all(rel <= float3(kNfDims) - 1.5f);
}

// How much of the open sky's light reaches the air round p (inside the
// volume), by the flood's path to the sky: exp(-path / L), 0 with none in
// the reach -- the trilinear weights of the eight voxels round it, over the
// air ones (a ray's last point in air sits beside rock as often as not).
// 1 with no air round it: nothing known, the open air's rule.
float nf_sky_access(float3 p) {
    const float3 f = floor(p);
    const float3 t = p - f;
    float wa = 0.0f, ws = 0.0f;
    [unroll] for (int c = 0; c < 8; ++c) {
        const int3 off = int3(c & 1, (c >> 1) & 1, c >> 2);
        const float3 tw = lerp(1.0f - t, t, float3(off));
        const float w = tw.x * tw.y * tw.z;
        const int3 s = nf_wrap(int3(f) + off, kNfDims);
        if (u_density[s] >= 0.0f) continue;
        const uint d = u_sky[s];
        wa += w * (d >= 255u ? 0.0f : exp(-float(d) * nf_sky.x));
        ws += w;
    }
    return ws > 0.0f ? wa / ws : 1.0f;
}
// Below this a probe is in the dark (nf_gated) and a ray brings back nothing.
static const float kNfGateAccess = 0.01f;

// A surface voxel seeds the flood. The march tests occupancy > 0.5, which
// is density > 0, so a rock voxel is a seed and the distance that comes out
// is to the nearest rock voxel's CENTRE -- up to half a voxel further than
// the surface the trilinear occupancy actually crosses, which is why the
// march subtracts a voxel before stepping.
[numthreads(4, 4, 4)]
void cs_nf_dist_init(uint3 id : SV_DispatchThreadID) {
    const int3 r = int3(id);
    if (any(r >= kNfDims)) return;
    const int3 s = nf_wrap(nf_origin.xyz + r, kNfDims);
    u_seed_a[s] = u_occ[0][s] > 0.5f ? nf_seed_pack(r) : kNfNoSeed;
}

// One step. nf_level carries the jump in its low 16 bits and the direction
// in bit 16: clear is a -> b.
[numthreads(4, 4, 4)]
void cs_nf_dist_step(uint3 id : SV_DispatchThreadID) {
    const int3 r = int3(id);
    if (any(r >= kNfDims)) return;
    const int k = int(nf_level & 0xffffu);
    const bool a_to_b = (nf_level & 0x10000u) == 0u;
    const int3 s = nf_wrap(nf_origin.xyz + r, kNfDims);
    uint best = a_to_b ? u_seed_a[s] : u_seed_b[s];
    float bd = best == kNfNoSeed ? 1e30f : distance(float3(r), float3(nf_seed_unpack(best)));
    [unroll] for (int dz = -1; dz <= 1; ++dz)
        [unroll] for (int dy = -1; dy <= 1; ++dy)
            [unroll] for (int dx = -1; dx <= 1; ++dx) {
                const int3 q = r + int3(dx, dy, dz) * k;
                if (any(q < 0) || any(q >= kNfDims)) continue;
                const int3 qs = nf_wrap(nf_origin.xyz + q, kNfDims);
                const uint c = a_to_b ? u_seed_a[qs] : u_seed_b[qs];
                if (c == kNfNoSeed) continue;
                const float d = distance(float3(r), float3(nf_seed_unpack(c)));
                if (d < bd) { bd = d; best = c; }
            }
    if (a_to_b) u_seed_b[s] = best; else u_seed_a[s] = best;
}

// The distance in metres -- a voxel is 1 m -- capped, since past the cap a
// march has nothing more to gain from a longer step. nf_level's bit 0 says
// which seed volume the last step wrote.
[numthreads(4, 4, 4)]
void cs_nf_dist_out(uint3 id : SV_DispatchThreadID) {
    const int3 r = int3(id);
    if (any(r >= kNfDims)) return;
    const int3 s = nf_wrap(nf_origin.xyz + r, kNfDims);
    const uint c = (nf_level & 1u) == 0u ? u_seed_a[s] : u_seed_b[s];
    u_dist[s] = c == kNfNoSeed ? nf_dist.y
                               : min(nf_dist.y, distance(float3(r), float3(nf_seed_unpack(c))));
}

float nf_occ_point(float3 wp) {
    return g_nf_occ.Load(int4(nf_wrap(int3(floor(wp + 0.5f)), kNfDims), 0));
}

// The heightfield's map at (x, z): its uv, and whether it holds ground there.
bool nf_hf_uv(float2 xz, out float2 uv, out float top) {
    uv = float2((xz.x - l_hf.x) / kHfExtent, 1.0f - (xz.y - l_hf.y) / kHfExtent);
    top = kHfNone;
    if (l_hf.w < 0.5f || any(uv <= 0.0f) || any(uv >= 1.0f)) return false;
    top = g_hf_height.SampleLevel(g_gi_linear, uv, 0.0f).x;
    return top > kHfNone * 0.5f;
}

// The key light's visibility at a hit: one tap of the third cascade, and
// the clouds' shadow over it. NOT the cascade by distance, as the mist takes
// it: the near two are fitted to slices of the VIEW, and a hit behind or
// beside the camera falls outside their maps, where the border reads "lit"
// -- full sun on the walls of a sealed tunnel 12 m down. The third is fitted
// round the camera (380 m), so it holds the whole volume; its 0.19 m texels
// are far finer than the volume's metre.
float nf_key_visibility(float3 p) {
    float v = 1.0f;
    if (shadow_res >= 0.0f) {
        const float d = length(p - shadow_cam);
        if (d < shadow_split.w) {
            const uint c = max(2u, uint(l_shadow_frame.z + 0.5f));
            const float4 lp = mul(float4(p, 1.0f), light_vp[c]);
            const float2 suv = float2(lp.x * 0.5f + 0.5f, 0.5f - lp.y * 0.5f) * shadow_scale[c];
            v = g_shadow.SampleCmpLevelZero(g_shadow_cmp, float3(suv, float(c)), lp.z - 0.12f / shadow_depth_range[c]);
        }
    }
    return v * cloud_shadow_at(g_cloud_shadow, g_gi_linear, nf_cloud, kSunDir, p);
}

// What reaches a hit from the probes round it -- the sky through the
// openings and every bounce so far -- read from the buffer being written
// (a probe updated earlier this pass is a frame fresher; DDGI reads last
// frame's). Rock between the hit and a probe drops it, as in the reader.
// ADR-011 PHASE 3: THE CASCADE'S OWN PROBES, for a hit's bounce.
//
// THIS IS WHERE THE WHOLE OF A SEALED ROOM'S LEAK WAS, and the measurement
// is worth keeping because it looked like something else entirely. With the
// near field carrying the building alone, the sealed hut read 273 nits
// against 457 -- and with a piece hit's albedo set to 0 it read 6.19, which
// says the geometry, the gate, the reader and the blend were all right and
// every bit of the leak was in what a piece hit SENDS BACK. A wall's inner
// face was lit by nf_hit_irradiance, which gathers the 2 m probes round the
// hit, and in a 4 m room half of that bracket stands OUTSIDE the wall in
// full daylight. So the finer level feeds itself: a hit inside the cascade's
// box is lit by the cascade, whose probes are half a metre apart and all in
// the room, and only a hit beyond it falls back to the 2 m probes.
bool nf_cas_irradiance(float3 p, float3 n, out float3 res) {
    res = float3(0.0f, 0.0f, 0.0f);
    if (nf_cas_org.w == 0) return false;
    const float3 q = p + n * kNfCasCell;
    const float3 f = q / kNfCasCell - 0.5f;
    const int3 p0 = int3(floor(f));
    const float3 t = f - float3(p0);
    const int3 org = nf_cas_org.xyz;
    if (any(p0 < org + 1) || any(p0 + 1 > org + kNfCasDims - 2)) return false;
    float4 sv = 0.0f, sr = 0.0f, sg = 0.0f, sb = 0.0f;
    float wsum = 0.0f;
    [loop] for (int c = 0; c < 8; ++c) {
        const int3 o = int3(c & 1, (c >> 1) & 1, c >> 2);
        const int3 pq = p0 + o;
        const uint i4 = nf_cas_index(pq) * uint(kNfCasFloat4s);
        const float4 meta = u_cas[i4 + 4u];
        if (meta.x < 0.5f) continue;
        const float3 pc = nf_cas_centre(pq) + meta.yzw;
        const float3 v = pc - q;
        const float3 tw = lerp(1.0f - t, t, float3(o));
        const float dist = max(length(v), 1e-4f);
        const float3 dir = v / dist;
        const float bf = 0.5f + 0.5f * dot(dir, n);
        // The same visibility term the per-pixel reader uses, for the same
        // reason: a hit on a wall's inner face must not be lit by a probe
        // standing on the other side of it.
        uint4 bins;
        float4 bw;
        nf_cas_bins(-dir, bins, bw);
        const float2 mo = bw.x * nf_cas_moments(u_cas[i4 + uint(kNfCasDepth) + (bins.x >> 1u)], bins.x) +
                          bw.y * nf_cas_moments(u_cas[i4 + uint(kNfCasDepth) + (bins.y >> 1u)], bins.y) +
                          bw.z * nf_cas_moments(u_cas[i4 + uint(kNfCasDepth) + (bins.z >> 1u)], bins.z) +
                          bw.w * nf_cas_moments(u_cas[i4 + uint(kNfCasDepth) + (bins.w >> 1u)], bins.w);
        const float w = tw.x * tw.y * tw.z * (bf * bf + 0.05f) * nf_cas_visibility(mo, dist);
        sv += w * u_cas[i4 + 0u];
        sr += w * u_cas[i4 + 1u];
        sg += w * u_cas[i4 + 2u];
        sb += w * u_cas[i4 + 3u];
        wsum += w;
    }
    // Ask the level below, as the per-pixel reader does: see hfgi.hlsli.
    if (wsum <= 1e-6f) return false;
    const float inv = 1.0f / wsum;
    res = kSkyMean * hf_irradiance(sv * inv, n) +
          float3(hf_irradiance(sr * inv, n), hf_irradiance(sg * inv, n), hf_irradiance(sb * inv, n));
    return true;
}

// `strict`: the hit is on a PIECE, so the facing weight carries no floor.
// The floor (0.05) is there so a probe lying roughly in a TERRAIN surface's
// own plane still says something, and the occupancy's metre-resolution
// guess at that plane makes it worth having. A piece is 0.12 m of wall in a
// 2 m probe lattice: "roughly in its plane" is the probe STANDING OUTSIDE
// THE ROOM, and a twentieth of full daylight returned off every square
// metre of a sealed room's inner faces is most of what is left of its
// light. The cascade answers this inside its 16 m box, which is why a 4 m
// hut never showed it and a 12 m hall does.
float nf_piece_t(float3 o, float3 d, out float3 pn, out float3 pe);   // below

float3 nf_hit_irradiance(float3 p, float3 n, bool strict) {
    const float floor_w = strict ? 0.0f : 0.05f;
    const float3 q = p + n * 0.5f;
    const float3 f = (q - 1.0f) * 0.5f;
    const int3 p0 = int3(floor(f));
    const float3 t = f - float3(p0);
    const int3 op = nf_origin.xyz / 2;
    float4 sv = 0.0f, sr = 0.0f, sg = 0.0f, sb = 0.0f;
    float wsum = 0.0f;
    [loop] for (int c = 0; c < 8; ++c) {
        const int3 o = int3(c & 1, (c >> 1) & 1, c >> 2);
        const int3 pq = p0 + o;
        if (any(pq < op) || any(pq >= op + kNfProbeDims)) continue;
        const uint i4 = nf_probe_index(pq) * uint(kNfProbeFloat4s);
        const float4 meta = u_probes[i4 + 4u];
        if (meta.x < 0.5f) continue;
        const float3 pc = float3(pq * 2 + 1) + meta.yzw;
        const float3 v = pc - q;
        if (!nf_clear(q, pc)) continue;
        // AND THE PIECES. nf_clear marches the OCCUPANCY volume, which by
        // ADR-011 decision 6 has no pieces in it, so every probe standing
        // outside a room was "clear" of a hit on its inner wall -- and the
        // facing weight cannot reject them: a probe outside the wall is
        // BEHIND a wall's plane but beside a FLOOR's, so a floor hit a
        // metre from the wall gathered full daylight at a third of the
        // weight. That is the ~5,000 lux a sealed hall's hits were
        // returning. One box sweep settles it, the same tier the sun's own
        // test at a hit uses.
        if (strict && nf_piece_blocks(q, pc)) continue;
        const float3 tw = lerp(1.0f - t, t, float3(o));
        const float lenv = max(length(v), 1e-4f);
        const float3 dirv = v / lenv;
        const float bf = 0.5f + 0.5f * dot(dirv, n);
        // The same visibility term the per-pixel reader uses.
        uint4 bnv;
        float4 bwv;
        nf_probe_bins(-dirv, bnv, bwv);
        const uint dbv = i4 + uint(kNfProbeDepth);
        const float2 mov = nf_probe_moments(u_probes[dbv + (bnv.x >> 2u)], u_probes[dbv + (bnv.y >> 2u)],
                                            u_probes[dbv + (bnv.z >> 2u)], u_probes[dbv + (bnv.w >> 2u)],
                                            bnv, bwv);
        const float w = tw.x * tw.y * tw.z * (bf * bf + floor_w) * nf_cas_visibility(mov, lenv);
        sv += w * u_probes[i4 + 0u];
        sr += w * u_probes[i4 + 1u];
        sg += w * u_probes[i4 + 2u];
        sb += w * u_probes[i4 + 3u];
        wsum += w;
    }
    if (wsum <= 1e-6f) return float3(0.0f, 0.0f, 0.0f);
    const float inv = 1.0f / wsum;
    return kSkyMean * hf_irradiance(sv * inv, n) +
           float3(hf_irradiance(sr * inv, n), hf_irradiance(sg * inv, n), hf_irradiance(sb * inv, n));
}

float nf_occ_lin(float3 wp) {
    return g_nf_occ.SampleLevel(g_nf_wrap, (wp + 0.5f) / float3(kNfDims), 0.0f);
}

// How far along the ray the nearest occluder is, kBgFar if none. ONCE A
// RAY, not once a step: a box is an analytic intersection, which is the
// whole reason pieces can go in a march that is already paying for the
// terrain. Capped at kBgReach (14 m) as the build field's own rays are.
float nf_piece_t(float3 o, float3 d, out float3 pn, out float3 pe) {
    pn = float3(0.0f, 0.0f, 0.0f);
    pe = float3(0.0f, 0.0f, 0.0f);
    float best = kBgFar;
    const int n = int(nf_piece.x);
    [loop] for (int i = 0; i < n; ++i) {
        const float4 a = g_pieces[kNfPieceF4 * i];
        const float4 b = g_pieces[kNfPieceF4 * i + 1];
        const float4 c = g_pieces[kNfPieceF4 * i + 2];
        const float3 dw = o - a.xyz;
        if (!bg_box_in_reach(dw.x, dw.y, dw.z, b.x, b.y, b.z)) continue;
        float ox, oy, oz;
        bg_box_point(dw.x, dw.y, dw.z, a.w, b.w, c.x, c.y, ox, oy, oz);
        float dx, dy, dz;
        bg_dir_in_box(d.x, d.y, d.z, a.w, b.w, c.x, c.y, dx, dy, dz);
        const float t = bg_ray_t(ox, oy, oz, dx, dy, dz, b.x, b.y, b.z);
        if (t >= best) continue;
        best = t;
        pe = g_pieces[kNfPieceF4 * i + 3].rgb * nf_dist.w;   // the emission gain (--build-emit)
        // THE FACE, EXACTLY (ADR-011 decision 5, phase 2). The entry point
        // lies ON a face, so one of the three |coord| / extent is 1 and the
        // others are under it -- no bisection and no gradient, which is
        // what makes a piece hit better behaved than a terrain hit.
        const float3 l = float3(ox + dx * t, oy + dy * t, oz + dz * t);
        const float3 r = abs(l) / max(float3(b.x, b.y, b.z), 1e-6f);
        float3 ln = float3(0.0f, 0.0f, 0.0f);
        if (r.x >= r.y && r.x >= r.z)      ln.x = l.x >= 0.0f ? 1.0f : -1.0f;
        else if (r.y >= r.z)               ln.y = l.y >= 0.0f ? 1.0f : -1.0f;
        else                               ln.z = l.z >= 0.0f ? 1.0f : -1.0f;
        // Back into the world: the pitch, then the yaw, as the escape does.
        float qy = ln.y, qz = ln.z;
        if (c.y != 0.0f) bg_pitch_out(ln.y, ln.z, c.x, c.y, qy, qz);
        pn = float3(ln.x * a.w - qz * b.w, qy, ln.x * b.w + qz * a.w);
    }
    return best;
}

// IS A PIECE NEAR ENOUGH TO THIS PROBE TO MATTER? The gate's own question,
// and the cost of the whole change rests on its answer: a probe standing in
// open air inside a hut is ABOVE the terrain's top map, so today it is not
// under cover, does not trace, and copies the heightfield -- which is why
// the near field has never lit the inside of a building. The radius is a
// dial rather than a constant because how many probes this wakes is what
// phase 1 is measuring.

// The radiance a wall sends back along -d from hit point p (in air, just
// short of the rock), its normal from the occupancy's gradient. `sun_w`
// scales the sun (1 but on the fine level's fallback past kNfSplit);
// `near`: how near a local light may count (kNfLightNear, or the ray's
// footprint past kNfSplit); 0 lights none. `far`: a FAR hit, which skips the
// fast lights (below).
// What a PIECE sends back, where kNfWallAlbedo is what dug rock sends:
// `build.hlsl`'s grain is a function of model-space position and has no
// single colour of its own, so this is its mean, and it is a constant only
// until ADR-009 decision 11b gives pieces materials (ADR-011 open
// question 1).
static const float3 kNfPieceAlbedo = float3(0.36f, 0.26f, 0.16f);

float3 nf_hit(float3 p, float3 d, float3 pn, float3 pe, float sun_w, float near, bool far) {
    // A PIECE HANDS ITS OWN FACE NORMAL IN, and that is the whole reason a
    // piece hit is better behaved than a terrain one: the box test gives an
    // exact point and an exact normal where the terrain gets a bisection
    // and an occupancy gradient. Without it the gradient here is ZERO --
    // pieces are deliberately not in the occupancy volume (ADR-011
    // decision 6) -- and the fallback makes every piece a disc facing the
    // ray, so the sun's N.L is whatever the ray happened to be doing.
    const bool exact = dot(pn, pn) > 0.5f;
    float3 n;
    if (exact) {
        n = pn;
    } else {
        const float e = 0.5f;
        const float3 g = float3(nf_occ_lin(p + float3(e, 0, 0)) - nf_occ_lin(p - float3(e, 0, 0)),
                                nf_occ_lin(p + float3(0, e, 0)) - nf_occ_lin(p - float3(0, e, 0)),
                                nf_occ_lin(p + float3(0, 0, e)) - nf_occ_lin(p - float3(0, 0, e)));
        n = dot(g, g) > 1e-8f ? -normalize(g) : -d;
    }
    if (dot(n, d) > 0.0f) n = -n;   // it faces the ray that found it
    // Half a metre out is the terrain's bias, and it is there because the
    // occupancy is a metre-resolution guess at the mesh. A piece is exact,
    // so it wants the cascade's own bias and no more -- half a metre would
    // take the shadow lookup clean past an eave.
    const float bias = exact ? 0.1f : 0.5f;
    float3 E = float3(0.0f, 0.0f, 0.0f);
    // The sun. The volume's wall is a metre-resolution guess at the real
    // mesh, so the shadow is taken half a metre out along the normal.
    const float nl = dot(n, kSunDir);
    if (nl > 0.0f && sun_w > 0.0f) {
        float v = nf_key_visibility(p + n * bias);
        // AND THE PIECES, ANALYTICALLY, because the cascades cannot see
        // them. A hit's shadow is taken from the THIRD cascade (above) --
        // the only one fitted round the camera rather than a slice of the
        // view -- and its texels are 0.19 m with a normal offset of one and
        // a half of them. A wall is 0.12 m thick. So the lookup steps
        // straight through a sealed room's roof and the sun arrives at
        // 100 klx: the whole of what was left of the leak after the bounce
        // was fixed (223 nits against the 26.8 the build field gives). One
        // box sweep from the hit towards the sun settles it exactly, which
        // is the same tier the rest of this does -- declared occluders,
        // traced, not sampled.
        if (v > 0.0f && nf_piece.x > 0.0f) {
            float3 sn, se;
            if (nf_piece_t(p + n * 0.05f, kSunDir, sn, se) < kBgFar) v = 0.0f;
        }
        E += kSunLux * (nl * sun_w * v);
    }
    // Local lights, only those with a shadow (one past the 24th lights
    // through rock). Before the coarse level and the light timer they came
    // OUT: their bounce faded in through the probes' history, and a ray that
    // struck rock beside a flame -- the inverse square at a few tens of
    // centimetres -- lit its probe tenfold for a frame, and a torch-lit
    // tunnel pulsed 2 stops. Now the distance is held to kNfLightNear (the
    // footprint, far), and the probes a moving light reaches keep a short
    // memory (near_field.h light_memory).
    // At FAR hits too, since the coarse level: a fire 10 m down a tunnel had
    // reached walls past 6 m from a probe only second-hand. A far hit skips
    // a MOVING light (moved within 60 frames: the carried torch, always,
    // its flame wanders) -- the probes that see it from there keep a long
    // memory (the coarse level's 1 s) and would trail its old light; its
    // bounce reaches them through the fine probes round it, as before. A
    // light just placed is not moving: its far bounce fades in over that
    // memory, and a still (which settles from nothing) shows it whole.
    if (near > 0.0f && l_cluster.w > 0.5f) {
        const uint nlights = min(uint(l_cluster.w), nf_lights);
        [loop] for (uint i = 0u; i < nlights; ++i) {
            const LocalLightGpu Lg = g_lights[i];
            if (Lg.shadow < 0) continue;
            if (far && Lg.moving > 0.5f) continue;
            const float3 v = Lg.pos - p;
            const float d2 = dot(v, v);
            const float r2 = Lg.range * Lg.range;
            if (d2 >= r2) continue;
            const float3 l = v * rsqrt(max(d2, 1e-6f));
            const float ndl = dot(n, l);
            if (ndl <= 0.0f) continue;
            const float x = d2 / r2;
            const float w = saturate(1.0f - x * x);
            float3 El = Lg.intensity * (w * w / max(d2, near * near));
            if (Lg.type > 0.5f) El *= smoothstep(Lg.cos_outer, Lg.cos_inner, dot(-l, Lg.spot_dir));
            E += El * (ndl * local_shadow_taps(Lg, p + n * bias, n, l, true));
        }
    }
    // BIOMES_NF_PIECES_DARK: a piece OCCLUDES and sends nothing back,
    // which is the A/B for phase 2 by itself -- the same rays, the same
    // shadowing, and only what a hit RETURNS different.
    // A gain over 100 is the DEBUG probe: a piece hit returns a flat bright
    // red whatever the lighting says, which separates "no ray is hitting a
    // piece" from "the hit is lit and the answer is small".
    if (exact && nf_piece.z > 100.0f) return float3(50.0f, 0.0f, 0.0f);
    const float3 emit = pe;
    // The cascade where it reaches, the 2 m probes beyond it. An `if`, not
    // `||`: HLSL's does not short-circuit.
    float3 bounce;
    if (!nf_cas_irradiance(p, n, bounce)) bounce = nf_hit_irradiance(p, n, exact);
    E += bounce;
    // WHAT IT GIVES OFF (ADR-010 decision 7, ADR-011 phase 4): ADDED, after
    // the albedo, because a lamp is light leaving the surface rather than
    // light arriving at it. The emissive VOLUME and its direction payload
    // are gone with the build field: a probe ray that ends on a lamp simply
    // brings its radiance back, and the SH it lands in carries the
    // direction the volume used to store on its own.
    // nf_piece.z scales a PIECE's albedo only: 0 is "it occludes and sends
    // nothing back", 1 ships, and a large value is the probe that tells a
    // small honest answer apart from a broken one.
    const float3 L = (exact ? kNfPieceAlbedo * nf_piece.z : kNfWallAlbedo) * (E * (1.0f / kPi)) + emit;
    return (any(isnan(L)) || any(isinf(L))) ? float3(0.0f, 0.0f, 0.0f) : L;
}

// The heightfield's answer for a ray that got out (its map's uv, if on
// it): its sky visibility and bounce in direction d, irradiance / pi of the
// SH.
void nf_escape(bool on_map, float2 uv, float3 d, out float vis, out float3 rad) {
    if (on_map) {
        vis = hf_irradiance(g_hf_vis.SampleLevel(g_gi_linear, uv, 0.0f), d) * (1.0f / 3.14159265f);
        rad = float3(hf_irradiance(g_hf_r.SampleLevel(g_gi_linear, uv, 0.0f), d),
                     hf_irradiance(g_hf_g.SampleLevel(g_gi_linear, uv, 0.0f), d),
                     hf_irradiance(g_hf_b.SampleLevel(g_gi_linear, uv, 0.0f), d)) * (1.0f / 3.14159265f);
    } else {
        vis = saturate(0.5f + d.y);   // off the map: open air, sky above
        rad = float3(0.0f, 0.0f, 0.0f);
    }
}

// Directions from the square, y the pole: Clarberg's EQUAL-AREA octahedral
// map ("Fast Equal-Area Mapping of the (Hemi)Sphere using SIMD", 2008), so
// every bin and every stratum of one stands for the same solid angle. The
// plain octahedral map's strata run from 0.32 to 1.65 of the mean, and a
// sunlit patch landing in a heavy one made a probe jump (the stairwell's
// mouth: 202 pixels a frame against 19). uv in [0, 1]^2; only decoded --
// rays know their bin.
float3 nf_oct_dec(float2 uv) {
    const float2 p = uv * 2.0f - 1.0f;
    const float2 a = abs(p);
    const float dd = 1.0f - (a.x + a.y);
    const float r = 1.0f - abs(dd);
    const float phi = (r <= 0.0f ? 1.0f : (a.y - a.x) / r + 1.0f) * (3.14159265f / 4.0f);
    const float sxy = r * sqrt(max(2.0f - r * r, 0.0f));
    const float x = (p.x >= 0.0f ? 1.0f : -1.0f) * cos(phi) * sxy;
    const float z = (p.y >= 0.0f ? 1.0f : -1.0f) * sin(phi) * sxy;
    const float y = (dd >= 0.0f ? 1.0f : -1.0f) * (1.0f - r * r);
    return normalize(float3(x, y, z));
}

// The straight line from a to b crosses no rock, b included (nf_clear,
// hfgi.hlsli, leaves both ends out).
bool nf_clear_to(float3 a, float3 b) {
    const float3 v = b - a;
    const int n = max(int(ceil(length(v) * 2.0f)), 1);
    [loop] for (int i = 1; i <= n; ++i) {
        if (nf_occ_point(a + v * (float(i) / float(n))) > 0.5f) return false;
    }
    return true;
}

// Which of the eight coarse probes round a fine probe at o share its space:
// the line between them crosses no rock. Once a probe, by eight threads
// (cs_nf_probe), into gs_nf_cvis; the merge tested it from each ray's 6 m
// point, two 0.5 m marches of up to 14 m a coarse probe a ray, and was the
// fine pass's longest chain.
groupshared uint gs_nf_cvis;
bool nf_coarse_seen(float3 o, uint c) {
    const float3 f = (o - 4.0f) * 0.125f;
    const int3 B = int3(floor(f)) + int3(c & 1u, (c >> 1) & 1u, c >> 2);
    const int3 ob = nf_origin.xyz / 8;
    if (any(B < ob) || any(B >= ob + kNfCoarseDims)) return false;
    const float4 meta = u_coarse[nf_coarse_index(B)];
    if (meta.x < 0.5f || meta.x > 2.5f) return false;
    return nf_clear_to(o, float3(B * 8 + 4) + meta.yzw);
}

// The coarse level's radiance along d past kNfSplit, for a fine ray from o
// that got that far clear: its own bin (a fine ray is pinned to one, as a
// cascade's ray is to its four children) of the eight coarse
// probes round o, trilinearly, each by the share of its bin's rays that got
// kNfSplit clear from it (a), and only those whose own interval starts
// where this ray's does -- seen from the fine probe (nf_coarse_seen), and
// where its own 6 m point is air, that seen from this ray's. That is the cascades' parallax fix done
// as a visibility test: interpolating round o alone, a probe up on the
// surface over a tunnel's mouth answered "sunlit hillside" for a ray down
// the tunnel. False: none to take; the caller marches on itself.
bool nf_merge(float3 o, float3 d, uint bin, out float vis, out float3 rad, out float3 dbg) {
    dbg = float3(0.0f, 0.0f, 0.0f);
    vis = 0.0f;
    rad = float3(0.0f, 0.0f, 0.0f);
    const float3 f = (o - 4.0f) * 0.125f;   // coarse probe B stands at 8B + 4 (+ its offset)
    const int3 c0 = int3(floor(f));
    const float3 t = f - float3(c0);
    const int3 ob = nf_origin.xyz / 8;
    const float3 e = o + d * kNfSplit;
    float4 acc = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float wsum = 0.0f;
    [loop] for (int c = 0; c < 8; ++c) {
        const int3 off = int3(c & 1, (c >> 1) & 1, c >> 2);
        const int3 B = c0 + off;
        if (any(B < ob) || any(B >= ob + kNfCoarseDims)) continue;
        const uint ci = nf_coarse_index(B);
        const float4 meta = u_coarse[ci];
        if (meta.x < 0.5f || meta.x > 2.5f) continue;   // unplaced, or all rock
        dbg.x += 1.0f;
        const float3 tw = lerp(1.0f - t, t, float3(off));
        const float w = tw.x * tw.y * tw.z;
        const uint b4 = kNfCoarse + ci * 128u + bin * 2u;
        const float a = u_coarse[b4 + 1u].x;
        if (w * a <= 1e-5f) continue;
        dbg.y += 1.0f;
        const float3 pc = float3(B * 8 + 4) + meta.yzw;
        if ((gs_nf_cvis & (1u << uint(c))) == 0u) continue;   // not seen from the probe (nf_coarse_seen)
        // Where the probe's own interval starts in air, the ray's must see
        // it too: a probe up over a tunnel's mouth sees the hillside along
        // a ray that runs down the tunnel. Where it starts in rock (a probe
        // by the wall, a ray at an angle) the bin's other rays speak for it.
        // Only an OPEN coarse probe (meta.x 1) is tested: its bins are the
        // heightfield's daylight in every direction, the sunlit hillside
        // that failure took. A covered one traced its own rays underground.
        // Nested ifs: HLSL's && does not short-circuit.
        const float3 s = pc + d * kNfSplit;
        if (meta.x < 1.5f) {
            if (nf_inside(s)) {
                if (nf_occ_point(s) < 0.5f) {
                    if (!nf_clear_to(e, s)) continue;
                }
            }
        }
        dbg.z += 1.0f;
        acc += w * u_coarse[b4];
        wsum += w * a;
    }
    if (wsum <= 1e-4f) return false;
    vis = acc.w / wsum;
    rad = acc.rgb / wsum;
    return true;
}

bool nf_piece_near_r(float3 c, float r) {
    const int n = int(nf_piece.x);
    if (r <= 0.0f) return false;   // boxes tested, the gate left alone
    [loop] for (int i = 0; i < n; ++i) {
        const float4 a = g_pieces[kNfPieceF4 * i];
        const float4 b = g_pieces[kNfPieceF4 * i + 1];
        const float3 dw = c - a.xyz;
        const float br = r + 1.733f * max(max(b.x, b.y), b.z);
        if (dot(dw, dw) <= br * br) return true;
    }
    return false;
}
bool nf_piece_near(float3 c) { return nf_piece_near_r(c, nf_piece.y); }

// One ray from o along d, marched through the occupancy at its finest
// level -- a cone's coarse levels average a 6 m roof into a half-open one,
// and the sealed chamber of --leak-test lit to 18 nits through it. The
// coarse mip only SKIPS: where a 4 m cell holds no rock at all the ray
// strides to its far side. A ray that rises above the heightfield's top
// surface, or leaves the volume, carries back the heightfield's sky
// visibility and bounce in its direction (nf_escape); one that meets rock
// carries what the wall sends back (nf_hit).
//
// `fine`: the fine level -- past kNfSplit clear it takes the coarse level
// (nf_merge) and stops, or marches on to 48 m where there is none, its sun
// faded with distance. Otherwise the coarse level's ray: `a` is 0 where it
// meets rock before kNfSplit -- its interval starts in rock, and it has
// nothing to say -- and its hits are lit by the sun (faded, kNfCoarseSunFar)
// and the static local lights (nf_hit).
void nf_march(float3 o, float3 d, uint bin, bool fine, bool merge, out float a, out float vis, out float3 rad,
              out float hit_t) {
    a = 1.0f;
    vis = 0.0f;
    rad = float3(0.0f, 0.0f, 0.0f);
    // HOW FAR THIS RAY GOT, for the visibility term. A ray that met something
    // reports where; one that got out, ran out, or handed over to the coarse
    // level reports FAR, which is the honest answer for a reader two metres
    // away either way.
    hit_t = kNfProbeDepthMax;
    float t = 0.3f, t_air = 0.0f;
    bool tried = !fine || !merge;
    uint outcome = 0u;   // 0 ran out (dark), 1 got out, 2 met rock
    // ADR-011 phase 1: the nearest occluder along this ray, worked out once.
    // A hit on one is treated as rock for now -- it stops the ray and takes
    // the wall albedo -- because what a piece hit RETURNS is phase 2 and
    // this phase is only allowed to measure.
    float3 piece_n = float3(0.0f, 0.0f, 0.0f), piece_e = float3(0.0f, 0.0f, 0.0f);
    const float t_piece = nf_piece.x > 0.0f ? nf_piece_t(o, d, piece_n, piece_e) : kBgFar;
    bool on_piece = false;
    float esc = 1.0f;    // the sky access of the air a ray left the volume by
    float2 uv_out = 0.0f;
    bool on_out = false;
    [loop] for (int i = 0; i < 128; ++i) {
        if (t >= t_piece) { t_air = t_piece; outcome = 2u; on_piece = true; break; }
        const float3 q = o + d * t;
        float2 uv;
        float top;
        const bool on_map = nf_hf_uv(q.xz, uv, top);
        const bool above = on_map && q.y > top + 1.0f;
        if (!nf_inside(q) || above) {
            // A PIECE STILL AHEAD IS NOT AN ESCAPE, and for the whole of
            // ADR-011 phase 4 it was (fixed 2026-12-03). `above` means
            // higher than the TERRAIN's top surface -- which inside a
            // building standing on open ground is true of nearly every
            // probe in it. So every ray of every 2 m probe in a room left
            // at t = 0.3 carrying the heightfield's full daylight, before
            // the march had gone anywhere near the wall three metres off:
            // the piece occlusion of the 2 m level was dead above ground,
            // and the only thing darkening a room was the 0.5 m cascade,
            // whose box is 16 x 12 x 16 m round the camera. Hence a sealed
            // hall lit like an open field past about six metres.
            // The nearest box is already worked out once a ray (t_piece)
            // and the loop's own first line has just established that it
            // lies AHEAD of t, so this throws nothing away and costs
            // nothing: above the top surface the terrain has nothing more
            // to say, and the ray goes straight to the piece.
            if (t_piece < kBgFar) { t_air = t_piece; outcome = 2u; on_piece = true; break; }
            if (!above) {
                esc = nf_sky_access(o + d * t_air);
                if (esc <= kNfGateAccess * 0.1f) break;   // outcome 0: dark
            }
            outcome = 1u;
            uv_out = uv;
            on_out = on_map;
            break;
        }
        const float3 uvw = (q + 0.5f) / float3(kNfDims);
        // A3/D2: with a distance field the field IS the occupancy test --
        // a voxel at distance zero is rock -- so sphere tracing replaces
        // the mip 0 sample rather than adding a fetch to it. The first
        // version kept both and was slower for that reason alone, which
        // would have been the wrong thing to conclude.
        const bool sphere = nf_dist.x > 0.0f;   // uniform: a scalar branch
        float sd = 0.0f;
        if (sphere) sd = u_dist[nf_wrap(int3(floor(q + 0.5f)), kNfDims)];
        // THE ROCK TEST STAYS THE TRILINEAR OCCUPANCY even when sphere
        // tracing, and that was measured rather than assumed. Letting the
        // distance field be the test as well -- rock is a voxel at distance
        // zero -- saves a fetch and LEAKS: the trilinear occupancy crosses
        // 0.5 half a voxel before the rock voxel's centre, so a ray grazing
        // a wall never enters a rock voxel and escapes where it should have
        // hit. The tunnel came out 48% brighter (mean luma 4.69 -> 6.95,
        // 37% of pixels moved) and it was STILL slower than the fixed step.
        if (g_nf_occ.SampleLevel(g_nf_wrap, uvw, 0.0f) > 0.5f) {
            // Rock: close in on the surface from the last point in air.
            float ta = t_air, tb = t;
            [unroll] for (int k = 0; k < 3; ++k) {
                const float tm = 0.5f * (ta + tb);
                if (nf_occ_lin(o + d * tm) > 0.5f) tb = tm;
                else ta = tm;
            }
            t_air = ta;
            outcome = 2u;
            break;
        }
        t_air = t;
        if (!tried && t >= kNfSplit) {
            tried = true;
            if (nf_dbg == 3u) continue;
            float3 dbg;
            const bool merged = nf_merge(o, d, bin, vis, rad, dbg);
            if (nf_dbg == 2u) { rad = dbg * 12.0f; return; }
            if (merged) {
                if (nf_dbg == 1u) rad = float3(50.0f, 0.0f, 0.0f);
                return;
            }
            if (nf_dbg == 1u) { rad = float3(0.0f, 50.0f, 0.0f); return; }
        }
        if (sphere) {
            // The field is the distance to the nearest rock voxel's CENTRE,
            // and the surface the trilinear occupancy crosses can be half a
            // voxel nearer, so a whole voxel comes off before stepping --
            // and the step never falls below the fixed march's own 0.5 m,
            // or a ray creeping along a wall would spend its 128 iterations
            // going nowhere.
            t += max(0.5f, sd - 1.0f);
        } else {
        // Empty 4 m cell (mip 2 is its mean; zero is no rock at all): stride.
        // (Stepping to the exit of empty 2 m and 4 m cells instead, as a DDA,
        // was tried: down a 4 m tunnel hardly a 2 m cell is all air, and the
        // extra mip reads made the coarse pass slower, 0.038 -> 0.046 ms.)
        const float coarse = g_nf_occ.SampleLevel(g_nf_wrap, uvw, 2.0f);
        t += coarse <= 0.0f ? 2.0f : 0.5f;
        }
        if (t > (fine || nf_live.w <= 0.0f ? 48.0f : nf_live.w)) break;
    }
    if (outcome == 1u) {
        nf_escape(on_out, uv_out, d, vis, rad);
        vis *= esc;
        rad *= esc;
    } else if (outcome == 2u) {
        hit_t = min(t_air, kNfProbeDepthMax);
        if (!fine && t_air < kNfSplit) { a = 0.0f; return; }
        const bool near_hit = t_air < kNfSplit;
        const float sun_w = (fine && near_hit) ? 1.0f
                          : fine ? 1.0f - smoothstep(kNfSunNear, kNfSunFar, t_air)
                                 : 1.0f - smoothstep(kNfSplit, kNfCoarseSunFar, t_air);
        const float near = near_hit ? kNfLightNear
                         : nf_far_lights < 0.5f ? 0.0f
                         : max(kNfLightNear, t_air * (fine ? kNfFootFine : kNfFootCoarse));
        rad = nf_hit(o + d * t_air, d, on_piece ? piece_n : float3(0.0f, 0.0f, 0.0f),
                     on_piece ? piece_e : float3(0.0f, 0.0f, 0.0f), sun_w, near, !near_hit);
    }
}

// One GROUP a probe and one THREAD a ray. A probe a thread walked its 64
// rays one after another -- up to 96 steps each, and a lit hit gathering 8
// neighbouring probes -- and the pass lasted as long as the slowest probe's
// serial chain: 0.8 ms at 1440p whether it traced 4,608 probes (play) or
// all 131k (a still), and twice that of 32 rays. A thread a ray makes the
// chain one ray long; the group sums the rays' SH in group memory.
// Dispatched (kNfProbeRowGroups, rows): the list is longer than one
// dimension's 65,535 groups in a still.
static const uint kNfProbeRowGroups = 256u;
// A hash for the rays' jitter.
uint nf_pcg(uint v) {
    const uint s = v * 747796405u + 2891336453u;
    const uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return (w >> 22u) ^ w;
}
groupshared float4 gs_nf_v[kNfRays];
groupshared float4 gs_nf_r[kNfRays];
groupshared float4 gs_nf_g[kNfRays];
groupshared float4 gs_nf_b[kNfRays];
// How far each ray got: one value per BIN, not reduced with the SH.
groupshared float  gs_nf_d[kNfRays];

// Within a fast light's reach (the carried torch, a campfire just placed):
// the probe's blend is the light's, short, so the bounce follows it.
bool nf_near_fast(float3 c) {
    bool near = false;
    [loop] for (uint i = 0u; i < nf_live2.x; ++i) {
        const float3 v = c - nf_fast[i].xyz;
        if (dot(v, v) < nf_fast[i].w) near = true;
    }
    return near;
}

// Sealed air (sky_access.h) with no light near: nothing there can send a
// probe anything. The sun and the sky cannot reach sealed air by
// definition, so only the local lights the hits are lit by (the frame's
// first nf_lights, shadowed) can -- a fine probe through its hits within
// kNfSplit and the probes round them, so a light's range + `reach`. In a
// cave world most covered air is sealed and unlit: 21,440 probes traced
// in a sealed 42 m chamber for nothing but black. A gated probe is held
// VALID and black, not switched off: off, the reader would fall back to
// the heightfield's covered branch, which can borrow light.
bool nf_gated(float3 c, float reach) {
    if (nf_gate == 0u || nf_sky_access(c) > kNfGateAccess) return false;
    if (l_cluster.w > 0.5f) {
        const uint nlights = min(uint(l_cluster.w), nf_lights);
        [loop] for (uint i = 0u; i < nlights; ++i) {
            const LocalLightGpu Lg = g_lights[i];
            if (Lg.shadow < 0) continue;
            const float3 v = Lg.pos - c;
            const float r = Lg.range + reach;
            if (dot(v, v) < r * r) return false;
        }
    }
    return true;
}
static const float kNfGateFine = kNfSplit + 2.0f;   // a hit's reach, and the probes round it

void nf_write_dark(uint o4) {
    [unroll] for (int z = 0; z < 4; ++z) u_probes[o4 + uint(z)] = float4(0.0f, 0.0f, 0.0f, 0.0f);
    u_probes[o4 + 4] = float4(1.0f, 0.0f, 0.0f, 0.0f);
}

// What a probe at c needs: 1 a copy of the heightfield, 2 off, 3 traced
// (from c + off); uv its place on the heightfield's map.
//
// At or over the top surface: open air, which the heightfield already
// answers -- and a probe there only matters to a reader under the surface
// as a neighbour, which its occupancy test mostly rejects. Tracing these
// (their sideways rays crawl along the ground at 0.5 m steps) was most of
// +0.8 ms on an open-ground walk at 1440p. Traced only under real cover:
// under the 1 m top surface (a tunnel, a roof), or more than 1.5 m under
// the heightfield's 2 m map (a narrow pit, which the map's texel maximum
// spans). Open air over a slope also sits under that maximum; tracing it --
// and since the hits are lit, lighting every hit -- doubled the walking cost.
uint nf_probe_mode(float3 c, out float2 uv, out float3 off) {
    off = float3(0.0f, 0.0f, 0.0f);
    float top;
    const float ttop = g_nf_top.Load(int3(nf_wrap(int3(int(floor(c.x + 0.5f)), 0, int(floor(c.z + 0.5f))), kNfDims).xz, 0));
    if (nf_hf_uv(c.xz, uv, top) && c.y > top - 1.5f && c.y > ttop - 0.5f)
        return nf_piece_near(c) ? 3u : 1u;   // ADR-011 phase 1: a building is cover too
    // In rock: move it out into the nearest air along an axis, or switch it
    // off. A probe in rock would see nothing and darken the air beside it.
    if (nf_occ_point(c) <= 0.5f) return 3u;
    static const float3 kTry[6] = {float3(0, 0.9f, 0), float3(0.9f, 0, 0), float3(-0.9f, 0, 0),
                                   float3(0, 0, 0.9f), float3(0, 0, -0.9f), float3(0, -0.9f, 0)};
    uint mode = 2u;
    [loop] for (int q = 0; q < 6 && mode == 2u; ++q) {
        if (nf_occ_point(c + kTry[q]) < 0.5f) { off = kTry[q]; mode = 3u; }
    }
    return mode;
}

// One probe. `from_live`: the live pass, its entry from the GPU's own list
// (every probe under cover, in turns); else the CPU's list -- every probe,
// in a still (play's list goes through cs_nf_classify).
void nf_probe_body(uint li, uint k, bool from_live) {
    bool live;
    uint entry;
    uint interval = 1u;
    if (from_live) {
        uint start, count;
        nf_live_share(u_aux[nf_count_slot()], max(nf_live2.z, 1u), kNfLiveMax, start, count, interval);
        live = li < count;
        entry = live ? u_aux[kAuxFine + start + li] : 0u;
    } else {
        live = li < nf_probes;
        entry = live ? g_probe_list[li] : 0u;
    }
    const uint pi = entry & 0x1FFFFFFFu;
    const int3 s = int3(pi % uint(kNfProbeDims.x), (pi / uint(kNfProbeDims.x)) % uint(kNfProbeDims.y),
                        pi / uint(kNfProbeDims.x * kNfProbeDims.y));
    const int3 op = nf_origin.xyz / 2;
    const int3 p = op + nf_wrap(s - op, kNfProbeDims);
    const float3 c = float3(p * 2 + 1);
    const uint o4 = pi * uint(kNfProbeFloat4s);

    // What the probe needs, the same in every thread of its group (so the
    // barriers below stay in uniform flow): 0 nothing (past the list), 1 a
    // copy of the heightfield, 2 switched off, 3 traced (nf_probe_mode).
    uint mode = 0u;
    float2 uv = 0.0f;
    float3 off = float3(0.0f, 0.0f, 0.0f);
    if (live) mode = nf_probe_mode(c, uv, off);
    if (mode == 3u && nf_gated(c + off, kNfGateFine)) mode = 4u;   // held dark, not traced
    // A probe in sealed air traced for a light near it takes no coarse bins:
    // the coarse probes there are gated (cs_nf_live), and finding which it
    // sees cost more than its rays marching on themselves -- the torch in the
    // 4 m tunnel 0.29 ms against 0.16 with the coarse level off, the same
    // still. Uniform over the group, as mode is.
    const bool merge = !(mode == 3u && nf_gate != 0u && nf_sky_access(c + off) <= kNfGateAccess);
    const bool settle = nf_settle != 0xFFFFFFFFu;
    const bool fresh = from_live ? (u_aux[pi] & kNfModeFresh) != 0u : (entry & 0x80000000u) != 0u;

    // This thread's ray: octahedral bin k of 8 x 8, jittered inside it by a
    // hash of the probe and the update, weighted by the solid angle it stands
    // for, projected into L1 SH as radiance: c0 += L Y00 dw, c1 += L Y1 d dw.
    // Pinned to its bin, a ray that gets kNfSplit clear takes exactly the
    // coarse level's mean over that bin. It was a Fibonacci set turned per
    // probe and per update, which made WHICH coarse bin a ray landed in a
    // lottery: a bright bin (a sunlit mouth 25 m off) caught by one ray or
    // three, and a tunnel's meter wandered 4x over seconds.
    if (k == 0u) gs_nf_cvis = 0u;
    GroupMemoryBarrierWithGroupSync();
    if (mode == 3u && merge && k < 8u && nf_coarse_seen(c + off, k)) InterlockedOr(gs_nf_cvis, 1u << k);
    GroupMemoryBarrierWithGroupSync();
    float4 sv = 0.0f, sr = 0.0f, sg = 0.0f, sb = 0.0f;
    // The probe's history, read before thread 0 overwrites the meta: every
    // thread needs the blend it implies for its OWN bin's moments.
    const float was_valid = live ? u_probes[o4 + 4u].x : 0.0f;
    // FAR unless a ray says otherwise, which is what the modes that cast no
    // rays want: a heightfield copy (mode 1) is open air and must be fully
    // visible to every reader, and one held dark (4) is already dark by its
    // SH rather than by being rejected.
    float ray_dist = kNfProbeDepthMax;
    if (mode == 3u) {
        // JITTERED BY AN R2 SEQUENCE OVER THE PROBE'S UPDATES, from a
        // hashed start per ray -- the coarse level's rule, and the
        // cascade's. It was a fresh hash each update, and that was RIGHT
        // for as long as the CPU's round robin was the only thing that
        // traced: it came back to a probe every ~32 frames, a stride that
        // walks a sequence slowly across a bin, so updates in a row all
        // missed a sunlit patch and then all caught it -- the stairwell's
        // mouth jumped on 8,467 pixels. THE LIVE PASS CHANGED THAT and the
        // jitter did not follow: every covered probe is traced every other
        // frame now, which is the coarse level's case and not the round
        // robin's, and an accumulator wants its samples SPREAD rather than
        // independent. The stride between a probe's own updates is not
        // exactly two (the list is compacted afresh each frame, so which
        // half it falls in moves), and that costs nothing: any integer
        // stride of an irrational rotation is still equidistributed.
        // BIOMES_NF_FINE_HASH restores the hash.
        const uint seq = settle ? nf_settle + nf_level : nf_live2.y;
        const bool r2 = nf_sky.z > 0.0f;   // uniform: a scalar branch
        const uint hb = pi * 7919u + k * 104729u;
        const uint h0 = nf_pcg(r2 ? hb + 1u : (nf_seed ^ hb)), h1 = nf_pcg(h0 + 0x68E31DA4u);
        float2 jit = float2(float(h0 & 0xFFFFu), float(h1 & 0xFFFFu)) / 65536.0f;
        if (r2) jit = frac(jit + float(seq) * float2(0.75487766f, 0.56984029f));
        const float3 d = nf_oct_dec((float2(float(k & 7u), float(k >> 3)) + jit) / 8.0f);
        const float dw = 4.0f * 3.14159265f / float(kNfRays);
        float a, vis;
        float3 rad;
        nf_march(c + off, d, k, true, merge, a, vis, rad, ray_dist);
        const float4 basis = float4(kHfY00, kHfY1 * d) * dw;
        sv = vis * basis;
        sr = rad.r * basis;
        sg = rad.g * basis;
        sb = rad.b * basis;
    }
    gs_nf_v[k] = sv;
    gs_nf_r[k] = sr;
    gs_nf_g[k] = sg;
    gs_nf_b[k] = sb;
    gs_nf_d[k] = ray_dist;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint h = kNfRays / 2u; h > 0u; h >>= 1u) {
        if (k < h) {
            gs_nf_v[k] += gs_nf_v[k + h];
            gs_nf_r[k] += gs_nf_r[k + h];
            gs_nf_g[k] += gs_nf_g[k + h];
            gs_nf_b[k] += gs_nf_b[k + h];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    // THE DEPTH MOMENTS, BEFORE THE MODES THAT RETURN EARLY. Every mode
    // writes them: a slot that scrolled in from a probe standing inside a
    // wall would otherwise leave its near distances behind, and the next
    // probe to hold that slot -- open air, a heightfield copy -- would be
    // rejected by every reader round it. The blend is worked out per thread
    // from `was_valid` rather than from the meta thread 0 is about to
    // overwrite, and is 0 for any mode that cast no rays.
    float keep_d = 0.0f;
    if (mode == 3u && !fresh && was_valid >= 0.5f) {
        if (settle) {
            const float n = float(nf_settle + nf_level);
            keep_d = min(nf_keep_box, n / (n + 1.0f));
        } else if (from_live) {
            keep_d = pow(nf_near_fast(c) ? nf_live.y : nf_live.x, float(interval));
        } else {
            keep_d = nf_keep_box;
        }
    }
    // FOUR BINS TO A FLOAT4, so sixteen threads write them and not
    // sixty-four: two stores into the same structured element clobber each
    // other whole, whichever quarters they meant to touch.
    if (live && mode != 0u && k < 16u) {
        const uint di = o4 + uint(kNfProbeDepth) + k;
        const float4 old4 = u_probes[di];
        const float2 m0 = nf_blend_moment(gs_nf_d[4u * k + 0u], old4.x, keep_d);
        const float2 m1 = nf_blend_moment(gs_nf_d[4u * k + 1u], old4.y, keep_d);
        const float2 m2 = nf_blend_moment(gs_nf_d[4u * k + 2u], old4.z, keep_d);
        const float2 m3 = nf_blend_moment(gs_nf_d[4u * k + 3u], old4.w, keep_d);
        u_probes[di] = asfloat(uint4(nf_pack_moments(m0), nf_pack_moments(m1), nf_pack_moments(m2),
                                     nf_pack_moments(m3)));
    }
    if (k != 0u || mode == 0u) return;
    if (mode == 4u) {
        u_aux[pi] = 3u | kNfModeGated;
        nf_write_dark(o4);
        return;
    }
    u_aux[pi] = mode;
    if (mode == 1u) {
        u_probes[o4 + 0] = g_hf_vis.SampleLevel(g_gi_linear, uv, 0.0f);
        u_probes[o4 + 1] = g_hf_r.SampleLevel(g_gi_linear, uv, 0.0f);
        u_probes[o4 + 2] = g_hf_g.SampleLevel(g_gi_linear, uv, 0.0f);
        u_probes[o4 + 3] = g_hf_b.SampleLevel(g_gi_linear, uv, 0.0f);
        u_probes[o4 + 4] = float4(1.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    if (mode == 2u) {
        [unroll] for (int z = 0; z < 5; ++z) u_probes[o4 + uint(z)] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    // Blended into what the probe held, DDGI's way, by how often it is traced
    // (nf_keep_*, nf_live); a probe an edit dirtied starts over (`fresh`). A
    // still (or the frame a jump of the light starts over): the plain mean
    // of its updates so far, until the memory's blend is smaller.
    float keep;
    if (fresh || u_probes[o4 + 4].x < 0.5f) {
        keep = 0.0f;
    } else if (settle) {
        const float n = float(nf_settle + nf_level);
        keep = min(nf_keep_box, n / (n + 1.0f));
    } else if (from_live) {
        keep = pow(nf_near_fast(c) ? nf_live.y : nf_live.x, float(interval));
    } else {
        keep = nf_keep_box;
    }
    u_probes[o4 + 0] = lerp(gs_nf_v[0], u_probes[o4 + 0], keep);
    u_probes[o4 + 1] = lerp(gs_nf_r[0], u_probes[o4 + 1], keep);
    u_probes[o4 + 2] = lerp(gs_nf_g[0], u_probes[o4 + 2], keep);
    u_probes[o4 + 3] = lerp(gs_nf_b[0], u_probes[o4 + 3], keep);
    // 1 VALID, 2 VALID AND PIECE-AWARE. That second value is the reader's
    // gate since ADR-011 phase 4 took the building's own volume away: the
    // near field says where it knows about a building, and nothing else
    // has to. Every existing test is `meta.x < 0.5f`, so 2 reads as valid
    // everywhere that only asked whether a probe was there.
    u_probes[o4 + 4] = float4(nf_piece_near(c) ? 2.0f : 1.0f, off);
}

[numthreads(kNfRays, 1, 1)]
void cs_nf_probe(uint3 gid : SV_GroupID, uint k : SV_GroupIndex) {
    nf_probe_body(gid.y * kNfProbeRowGroups + gid.x, k, false);
}

// Play's CPU list (dirty probes and the round robin): a THREAD a probe, not
// a group -- placing and copying is a handful of loads, and a group of 64
// for each was most of the pass's fixed cost. A probe to trace is marked for
// the live pass (fresh, if dirty), which traces it in its turn.
[numthreads(64, 1, 1)]
void cs_nf_classify(uint3 id : SV_DispatchThreadID) {
    if (id.x >= nf_probes) return;
    const uint entry = g_probe_list[id.x];
    const uint pi = entry & 0x1FFFFFFFu;
    const int3 s = int3(pi % uint(kNfProbeDims.x), (pi / uint(kNfProbeDims.x)) % uint(kNfProbeDims.y),
                        pi / uint(kNfProbeDims.x * kNfProbeDims.y));
    const int3 op = nf_origin.xyz / 2;
    const float3 c = float3((op + nf_wrap(s - op, kNfProbeDims)) * 2 + 1);
    const uint o4 = pi * uint(kNfProbeFloat4s);
    float2 uv;
    float3 off;
    const uint mode = nf_probe_mode(c, uv, off);
    if (mode == 3u && nf_gated(c + off, kNfGateFine)) {
        u_aux[pi] = 3u | kNfModeGated;
        nf_write_dark(o4);
        return;
    }
    if (mode == 3u) {
        // A fresh one keeps its old light until its turn (a frame or two),
        // then starts over.
        u_aux[pi] = (entry & 0x80000000u) != 0u ? (3u | kNfModeFresh) : (3u | (u_aux[pi] & kNfModeFresh));
        return;
    }
    u_aux[pi] = mode;
    if (mode == 1u) {
        u_probes[o4 + 0] = g_hf_vis.SampleLevel(g_gi_linear, uv, 0.0f);
        u_probes[o4 + 1] = g_hf_r.SampleLevel(g_gi_linear, uv, 0.0f);
        u_probes[o4 + 2] = g_hf_g.SampleLevel(g_gi_linear, uv, 0.0f);
        u_probes[o4 + 3] = g_hf_b.SampleLevel(g_gi_linear, uv, 0.0f);
        u_probes[o4 + 4] = float4(1.0f, 0.0f, 0.0f, 0.0f);
    } else {
        [unroll] for (int z = 0; z < 5; ++z) u_probes[o4 + uint(z)] = float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
}

[numthreads(kNfRays, 1, 1)]
void cs_nf_probe_live(uint3 gid : SV_GroupID, uint k : SV_GroupIndex) {
    nf_probe_body(gid.y * kNfProbeRowGroups + gid.x, k, true);
}

// --- the coarse level ---------------------------------------------------------
//
// One GROUP a coarse probe, one thread a ray: 256 rays into 64 octahedral
// bins, four a bin, each jittered in its quarter of the bin, marched from
// the probe and counted from kNfSplit (nf_march). A bin keeps (a R, a G,
// a B, a vis) and a, a the share of its rays that got kNfSplit clear, both
// blended over updates: the fine rays (nf_merge) take a bin's light as the
// mean over its clear rays, so a direction the probe sees rock in does not
// darken one a fine probe sees open.
//
// Placement: the block's 512 lattice points, of those in air and under
// cover by the fine probes' own rule the one with least rock beside it,
// then nearest the block's centre; failing that, the nearest in open air, which takes the
// heightfield's answer in every bin; failing that, unplaced (all rock).
groupshared uint   gs_nc_best;
groupshared float4 gs_nc_meta;
groupshared uint   gs_nc_entry;
groupshared float  gs_nc_keep;
groupshared float4 gs_nc_c[kNfCoarseRays];
groupshared float2 gs_nc_a[kNfCoarseRays];

bool nf_covered(float3 c, out float2 uv) {
    float top;
    const float ttop = g_nf_top.Load(int3(nf_wrap(int3(int(floor(c.x + 0.5f)), 0, int(floor(c.z + 0.5f))), kNfDims).xz, 0));
    return !(nf_hf_uv(c.xz, uv, top) && c.y > top - 1.5f && c.y > ttop - 0.5f);
}

void nf_coarse_body(uint gi_in, uint k, bool from_live) {
    uint gi = gi_in, interval = 1u;
    if (from_live) {
        uint start, count;
        nf_live_share(u_aux[nf_count_slot() + 1u], max(nf_live2.w, 1u), 2048u, start, count, interval);
        gi += start;
    }
    // The live pass dispatches exactly the list's length (cs_nf_live_args).
    // The entry goes through group memory: read from a UAV, FXC takes it for
    // varying, and every barrier after a branch on it for an error (X3663).
    if (k == 0u) {
        const uint e = from_live ? u_aux[kAuxCoarse + gi] : g_coarse_list[gi];
        gs_nc_entry = e;
        gs_nc_best = 0xFFFFFFFFu;
        gs_nc_meta = u_coarse[e & 0xFFFFu];
    }
    GroupMemoryBarrierWithGroupSync();
    const uint entry = gs_nc_entry;
    const uint ci = entry & 0xFFFFu;
    const int3 s = int3(ci % uint(kNfCoarseDims.x), (ci / uint(kNfCoarseDims.x)) % uint(kNfCoarseDims.y),
                        ci / uint(kNfCoarseDims.x * kNfCoarseDims.y));
    const int3 ob = nf_origin.xyz / 8;
    const int3 base = (ob + nf_wrap(s - ob, kNfCoarseDims)) * 8;
    // Placed already (meta.x: 1 open, 2 covered, 3 all rock), until the
    // block is filled again (cs_nf_fill zeroes it): most blocks are solid
    // rock, and searching 512 points each lap was half the pass.
    const float4 m0 = gs_nc_meta;
    const bool known = m0.x > 0.5f && (entry & 0x80000000u) == 0u;
    // In play a covered probe is the live pass's; the round robin places
    // the unplaced and refreshes the open ones.
    const bool settle = nf_settle != 0xFFFFFFFFu;
    if (!from_live && !settle && known && m0.x > 1.5f && m0.x < 2.5f) return;   // the whole group
    if (!known) {
        [unroll] for (uint j = 0u; j < 2u; ++j) {
            const uint idx = k * 2u + j;
            const int3 o = int3(idx & 7u, (idx >> 3) & 7u, idx >> 6);
            const float3 wp = float3(base + o);
            if (nf_occ_point(wp) >= 0.5f) continue;
            // Rock beside it: a 4 m tunnel has few points with air all round.
            uint rock = 0u;
            rock += nf_occ_point(wp + float3(1, 0, 0)) >= 0.5f ? 1u : 0u;
            rock += nf_occ_point(wp - float3(1, 0, 0)) >= 0.5f ? 1u : 0u;
            rock += nf_occ_point(wp + float3(0, 1, 0)) >= 0.5f ? 1u : 0u;
            rock += nf_occ_point(wp - float3(0, 1, 0)) >= 0.5f ? 1u : 0u;
            rock += nf_occ_point(wp + float3(0, 0, 1)) >= 0.5f ? 1u : 0u;
            rock += nf_occ_point(wp - float3(0, 0, 1)) >= 0.5f ? 1u : 0u;
            float2 uv;
            const bool cov = nf_covered(wp, uv);
            const int3 dc = o - 4;
            const uint score = ((cov ? 0u : 1u) << 24) | (rock << 20) | (uint(dot(dc, dc)) << 9) | idx;
            InterlockedMin(gs_nc_best, score);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    uint mode;   // 1 open, 2 covered, 3 none (all rock)
    float3 off;
    if (known) {
        mode = uint(m0.x + 0.5f);
        off = m0.yzw;
    } else {
        const uint best = gs_nc_best;
        mode = best == 0xFFFFFFFFu ? 3u : ((best >> 24) == 0u ? 2u : 1u);
        const uint bi = best & 511u;
        off = float3(int3(bi & 7u, (bi >> 3) & 7u, bi >> 6) - 4);
    }
    const float3 pc = float3(base + 4) + off;
    if (k == 0u) {
        // Placed just now: start over.
        // A still: the plain mean of its updates so far, until the memory's
        // blend is the smaller (a still is too short for it to converge).
        float keep = from_live ? pow(nf_live.z, float(interval)) : nf_keep_coarse;
        if (settle) {
            const float n = float(nf_settle + nf_level);
            keep = min(keep, n / (n + 1.0f));
        }
        gs_nc_keep = known ? keep : 0.0f;
        if (!known) u_coarse[ci] = float4(float(mode), off);
    }
    if (mode == 3u) return;   // uniform: every thread read the same meta and best
    GroupMemoryBarrierWithGroupSync();

    // This thread's ray: bin k / 4, its quarter k % 4, jittered in it.
    const uint bin = k >> 2, q = k & 3u;
    // Jittered by a low-discrepancy sequence over the probe's updates (R2,
    // from a hashed start per ray): the bin's history covers its quarter
    // evenly, where fresh random points clumped and left a bright patch's
    // share to chance. The sequence steps once an UPDATE -- each frame in
    // play (the live pass traces every covered probe every frame), each
    // iteration in a still. It stepped once a lap of the round robin, and
    // once the live pass traced every frame, a probe re-traced the same 256
    // directions 16 frames running and blended them as new: the unlit
    // tunnel's meter came in bursts, 3x the noise.
    const uint seq = settle ? nf_settle + nf_level : nf_live2.y;
    const uint h0 = nf_pcg(ci * 9781u + k * 6271u + 1u), h1 = nf_pcg(h0 + 0x9E3779B9u);
    const float2 jit = frac(float2(float(h0 & 0xFFFFu), float(h1 & 0xFFFFu)) / 65536.0f +
                            float(seq) * float2(0.75487766f, 0.56984029f));
    const float2 cell = float2(float((bin & 7u) * 2u + (q & 1u)), float((bin >> 3) * 2u + (q >> 1)));
    const float3 d = nf_oct_dec((cell + jit) / 16.0f);
    const float dw = 1.0f;   // equal-area strata
    float a = 1.0f, vis = 0.0f;
    float3 rad = float3(0.0f, 0.0f, 0.0f);
    if (mode == 2u) {
        float coarse_t;
        nf_march(pc, d, bin, false, false, a, vis, rad, coarse_t);
    } else {
        float2 uv;
        float top;
        const bool on_map = nf_hf_uv(pc.xz, uv, top);
        nf_escape(on_map, uv, d, vis, rad);
    }
    gs_nc_c[k] = float4(rad, vis) * (a * dw);
    gs_nc_a[k] = float2(a * dw, dw);
    GroupMemoryBarrierWithGroupSync();
    if (q != 0u) return;
    // The bin's means, each ray by the solid angle it stands for.
    const float2 aw = gs_nc_a[k] + gs_nc_a[k + 1u] + gs_nc_a[k + 2u] + gs_nc_a[k + 3u];
    const float4 c4 = (gs_nc_c[k] + gs_nc_c[k + 1u] + gs_nc_c[k + 2u] + gs_nc_c[k + 3u]) / aw.y;
    const float a4 = aw.x / aw.y;
    const uint b4 = kNfCoarse + ci * 128u + bin * 2u;
    const float keep = gs_nc_keep;
    u_coarse[b4] = lerp(c4, u_coarse[b4], keep);
    u_coarse[b4 + 1u] = float4(lerp(a4, u_coarse[b4 + 1u].x, keep), 0.0f, 0.0f, 0.0f);
}

[numthreads(kNfCoarseRays, 1, 1)]
void cs_nf_coarse(uint3 gid : SV_GroupID, uint k : SV_GroupIndex) {
    nf_coarse_body(gid.x, k, false);
}

[numthreads(kNfCoarseRays, 1, 1)]
void cs_nf_coarse_live(uint3 gid : SV_GroupID, uint k : SV_GroupIndex) {
    nf_coarse_body(gid.x, k, true);
}

// --- the live lists -----------------------------------------------------------
//
// Of the 131k probes only those under cover trace (mode 3): a few hundred in
// a dug tunnel, the rest copy the heightfield or sit in rock. A round robin
// over all of them came back to each every ~32 frames, and a jump of the
// clock took ~10 s to leave the tunnels (1.5 s of memory a lap, the camera
// box's 0.35 s, the coarse level's 1 s, each bouncing off the others).
// Every probe every frame was 0.45 ms. So: the round robin only places and
// copies, and the probes it found tracing are listed here, on the GPU, and
// traced every frame by an indirect dispatch.
[numthreads(256, 1, 1)]
void cs_nf_live(uint3 id : SV_DispatchThreadID) {
    const uint i = id.x;
    uint slot;
    if (i < kNfProbes) {
        const uint a = u_aux[i];
        if ((a & 3u) == 3u) {
            // The gate, every frame both ways: a light carried in wakes the
            // probes it reaches this frame (fresh: they start over from
            // black), and one carried away leaves them dark.
            const int3 s = int3(i % uint(kNfProbeDims.x), (i / uint(kNfProbeDims.x)) % uint(kNfProbeDims.y),
                                i / uint(kNfProbeDims.x * kNfProbeDims.y));
            const int3 op = nf_origin.xyz / 2;
            const float3 c = float3((op + nf_wrap(s - op, kNfProbeDims)) * 2 + 1);
            const uint o4 = i * uint(kNfProbeFloat4s);
            const float3 off = (a & kNfModeGated) != 0u ? float3(0.0f, 0.0f, 0.0f) : u_probes[o4 + 4].yzw;
            if (nf_gated(c + off, kNfGateFine)) {
                if ((a & kNfModeGated) == 0u) {
                    u_aux[i] = 3u | kNfModeGated;
                    nf_write_dark(o4);
                }
                return;
            }
            if ((a & kNfModeGated) != 0u) u_aux[i] = 3u | kNfModeFresh;
            InterlockedAdd(u_aux[nf_count_slot()], 1u, slot);
            u_aux[kAuxFine + slot] = i;
        }
    } else if (i < kNfProbes + kNfCoarse) {
        const uint ci = i - kNfProbes;
        const float4 meta = u_coarse[ci];
        const float m = meta.x;
        bool gated = false;
        if (m > 1.5f && m < 2.5f) {
            const int3 s = int3(ci % uint(kNfCoarseDims.x), (ci / uint(kNfCoarseDims.x)) % uint(kNfCoarseDims.y),
                                ci / uint(kNfCoarseDims.x * kNfCoarseDims.y));
            const int3 ob = nf_origin.xyz / 8;
            // A coarse probe in sealed air is gated with lights or without:
            // the fine probes round a light carry its bounce -- a sealed fine
            // probe takes no coarse bins and marches to 48 m itself, its far
            // hits lit by the static lights (nf_hit). Measured when coarse
            // hits saw no lights at all: A/B with the coarse level off: a torch in the
            // sealed 42 m chamber and in the 4 m tunnel under spawn drew the
            // same still to 1 level in 255, for 0.36 and 0.16 ms of coarse.
            gated = nf_gate != 0u &&
                    nf_sky_access(float3((ob + nf_wrap(s - ob, kNfCoarseDims)) * 8 + 4) + meta.yzw) <= kNfGateAccess;
        }
        if (m > 1.5f && m < 2.5f && !gated) {   // placed under cover, and not gated
            InterlockedAdd(u_aux[nf_count_slot() + 1u], 1u, slot);
            u_aux[kAuxCoarse + slot] = ci;
        }
    }
}

[numthreads(1, 1, 1)]
void cs_nf_live_args() {
    uint start, n, interval;
    // Next frame's counts start from nothing.
    const uint next = kAuxCounts + 2u * ((nf_live2.y + 1u) & 1u);
    u_aux[next] = 0u;
    u_aux[next + 1u] = 0u;
    nf_live_share(u_aux[nf_count_slot()], max(nf_live2.z, 1u), kNfLiveMax, start, n, interval);
    u_args[0] = n == 0u ? 0u : min(n, kNfProbeRowGroups);   // a group a probe, in rows (cs_nf_probe)
    u_args[1] = (n + kNfProbeRowGroups - 1u) / kNfProbeRowGroups;
    u_args[2] = 1u;
    nf_live_share(u_aux[nf_count_slot() + 1u], max(nf_live2.w, 1u), 2048u, start, n, interval);
    u_args[3] = n;
    u_args[4] = 1u;
    u_args[5] = 1u;
}

// A jump of the light: every probe's history goes, valid flags included, so
// no probe reads a neighbour's daylight while the frame settles.
[numthreads(256, 1, 1)]
void cs_nf_clear(uint3 id : SV_DispatchThreadID) {
    if (id.x < kNfProbes * uint(kNfProbeFloat4s)) u_probes[id.x] = float4(0.0f, 0.0f, 0.0f, 0.0f);
}

// ---------------------------------------------------------------------------
// ADR-011 PHASE 3: THE 0.5 m ANALYTIC CASCADE.
//
// Phase 2 measured why this has to exist: with the near field carrying the
// building's light alone, a sealed hut read 73.6% of the untold room where
// the build field's 0.5 m lattice reads 5.9% -- 1.4x where 17x is wanted.
// The 2 m probe lattice cannot hold a 4 m room, because nf_sample brackets
// eight probes two metres apart and across a 4 m room that bracket straddles
// the wall. So the merge needs a level at the build field's own pitch, and
// this is it, on the near field's machinery instead of a volume of its own.
//
// THREE THINGS MAKE IT CHEAP ENOUGH TO BE WORTH DOING.
//  * It is ANALYTIC (decision 7): 32 rays against the boxes, no occupancy
//    march. A marching ray costs about 2.4x an analytic one, and 24,576
//    probes x 32 rays marching would be six times the pass it replaces.
//  * A ray that meets no piece takes THE 2 m LEVEL'S ANSWER in its own
//    direction, which is the cascade merge the fine and coarse levels
//    already do, one rung lower. The terrain, the sky, the escape and the
//    sky access all arrive that way, already paid for.
//  * It has a GATE. A probe with no piece within nf_piece.w is switched off
//    and the reader falls straight through to the 2 m level, so an unbuilt
//    world dispatches nothing at all.
//
// WHAT IT DELIBERATELY DOES NOT DO is test the pieces between itself and
// the 2 m probes it reads. A ray only reaches that fallback by missing
// every piece -- it is a ray that got OUT -- so the answer it wants is the
// one from outside, and the 2 m probes outside the room are exactly the
// ones carrying it. Weighting them by visibility would take the light back
// out of the doorway it just came through.
groupshared float4 gs_cas_v[kNfCasRays];
groupshared float4 gs_cas_r[kNfCasRays];
groupshared float4 gs_cas_g[kNfCasRays];
groupshared float4 gs_cas_b[kNfCasRays];
// How far each ray got, for the visibility term. Not reduced with the rest:
// the SH is one answer a probe and this is one PER BIN, which is the whole
// point of it.
groupshared float  gs_cas_d[kNfCasRays];
groupshared float4 gs_cas_src[8][4];
groupshared float  gs_cas_sw[8];
groupshared float3 gs_cas_off;

// FOUR TIMES THE 2 m LEVEL'S MEMORY. A blend of k over one frame is a
// memory of -dt / ln k, so a fourth root is four of them, and this level
// needs them: it estimates the whole sphere with HALF the rays (32 against
// 64), each ray's answer is a hard binary -- the sun through a box, not a
// smooth escape -- and its hits bounce off itself. Reasoning from variance
// alone says twice (0.976), and twice was MEASURED not to be enough: the
// hut snapshot with the near field carrying the building alone came out at
// 0.609 mean |dLuma| a frame against the shipping picture's 0.477, and at
// four times it is 0.260. The dynamic cases are not slowed by it, because
// a build change starts a probe over (`fresh`) and a probe near a fast
// light -- a carried torch -- takes that light's own short memory instead.
// nf_sky.w is 1 / that multiple, so it is a DIAL (BIOMES_NF_CAS_MEM).
float nf_cas_keep(float k) { return pow(saturate(k), nf_sky.w); }

// A probe's world index, 10 bits an axis: the box is 32 cells across, so two
// world indices sharing a storage slot differ by a multiple of 32 in some
// axis and a 10-bit field tells them apart up to 512 m of travel in one
// frame -- past which the CPU asks for every probe fresh anyway.
uint nf_cas_id(int3 p) {
    return 1u | ((uint(p.x) & 1023u) << 1) | ((uint(p.y) & 1023u) << 11) | ((uint(p.z) & 1023u) << 21);
}
int3 nf_cas_world(uint i) {
    const int3 s = int3(int(i % 32u), int((i / 32u) % 24u), int(i / (32u * 24u)));
    const int3 o = nf_cas_org.xyz;
    return o + ((((s - o) % kNfCasDims) + kNfCasDims) % kNfCasDims);
}

// One of the eight 2 m probes bracketing q: its trilinear weight and its SH,
// dropped where rock lies between (the terrain's own occupancy, which this
// level does not trace for itself).
void nf_cas_src(float3 q, uint c, out float w, out float4 sv, out float4 sr, out float4 sg, out float4 sb) {
    w = 0.0f;
    sv = sr = sg = sb = float4(0.0f, 0.0f, 0.0f, 0.0f);
    const float3 f = (q - 1.0f) * 0.5f;
    const int3 p0 = int3(floor(f));
    const float3 t = f - float3(p0);
    const int3 op = nf_origin.xyz / 2;
    const int3 o = int3(int(c & 1u), int((c >> 1) & 1u), int(c >> 2));
    const int3 pq = p0 + o;
    if (any(pq < op) || any(pq >= op + kNfProbeDims)) return;
    const uint i4 = nf_probe_index(pq) * uint(kNfProbeFloat4s);
    const float4 meta = u_probes[i4 + 4u];
    if (meta.x < 0.5f) return;
    const float3 pc = float3(pq * 2 + 1) + meta.yzw;
    if (!nf_clear_to(q, pc)) return;
    const float3 tw = lerp(1.0f - t, t, float3(o));
    w = tw.x * tw.y * tw.z;
    sv = w * u_probes[i4 + 0u];
    sr = w * u_probes[i4 + 1u];
    sg = w * u_probes[i4 + 2u];
    sb = w * u_probes[i4 + 3u];
}

// Every cascade probe, a thread each: freshness, the gate, and the list the
// trace is dispatched over. A gated probe is written INVALID rather than
// dark -- unlike the 2 m level, whose off probes would send the reader back
// to the heightfield's covered branch, this one has the 2 m level under it
// and falling through is exactly right.
[numthreads(64, 1, 1)]
void cs_nf_cas_list(uint3 id : SV_DispatchThreadID) {
    if (nf_cas_org.w == 0 || id.x >= kNfCasCount) return;
    const uint i = id.x;
    const int3 P = nf_cas_world(i);
    const float3 c = nf_cas_centre(P);
    const uint want = nf_cas_id(P);
    const bool fresh = nf_cas_org.w > 1 || u_cas_aux[kNfCasHeld + i] != want;
    u_cas_aux[kNfCasHeld + i] = want;
    if (!nf_piece_near_r(c, nf_piece.w)) {
        u_cas[i * uint(kNfCasFloat4s) + 4u] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    uint slot;
    InterlockedAdd(u_cas_aux[kNfCasBuild], 1u, slot);
    if (slot < kNfCasCount) u_cas_aux[kNfCasList + slot] = i | (fresh ? 0x80000000u : 0u);
}

[numthreads(1, 1, 1)]
void cs_nf_cas_args() {
    const uint n = min(u_cas_aux[kNfCasBuild], kNfCasCount);
    u_cas_aux[kNfCasFrozen] = n;
    u_cas_aux[kNfCasBuild] = 0u;   // for the next frame's list, no clear pass
    u_args[6] = n;
    u_args[7] = 1u;
    u_args[8] = 1u;
}

// One group a probe, one thread a ray.
//
// EVERY BARRIER HERE IS IN STRAIGHT-LINE FLOW, and the list's length is
// why: FXC cannot prove a buffer load is the same in every lane, so an
// early `return` past it makes the reduction's syncs illegal (X4026). So a
// group past the end of the list runs the whole kernel with `live` false
// and stores nothing -- which is what nf_probe_body does for the same
// reason.
[numthreads(kNfCasRays, 1, 1)]
void cs_nf_cas_trace(uint3 gid : SV_GroupID, uint k : SV_GroupIndex) {
    const uint n = u_cas_aux[kNfCasFrozen];
    const bool live = gid.x < n;
    const uint entry = live ? u_cas_aux[kNfCasList + gid.x] : 0u;
    const uint i = entry & 0x7FFFFFFFu;
    const bool fresh = (entry & 0x80000000u) != 0u;
    const uint o4 = i * uint(kNfCasFloat4s);
    const int3 P = nf_cas_world(i);
    const float3 c = nf_cas_centre(P);

    // PIECES OVERLAP ON PURPOSE (ADR-010 A1), so a probe inside the wood is
    // stepped out by the nearest face, repeatedly: stopping at the first
    // piece that holds the point leaves it inside the second at every
    // deliberate intersection, and a probe that reads sealed drags the
    // surface above it dark through the trilinear fetch. Worked out once
    // for the group rather than once a ray.
    if (k == 0u) {
        float3 off = float3(0.0f, 0.0f, 0.0f);
        const int np = live ? int(nf_piece.x) : 0;
        [loop] for (int ep = 0; ep < BG_ESCAPE_PASSES; ++ep) {
            bool moved = false;
            [loop] for (int b = 0; b < np; ++b) {
                const float4 a = g_pieces[kNfPieceF4 * b];
                const float4 h = g_pieces[kNfPieceF4 * b + 1];
                const float4 q = g_pieces[kNfPieceF4 * b + 2];
                const float3 dw = c + off - a.xyz;
                float ex, ey, ez;
                if (bg_escape_box(dw.x, dw.y, dw.z, a.w, h.w, q.x, q.y, h.x, h.y, h.z, ex, ey, ez)) {
                    off += float3(ex, ey, ez);
                    moved = true;
                }
            }
            if (!moved) break;
        }
        gs_cas_off = off;
    }
    GroupMemoryBarrierWithGroupSync();
    const float3 cc = c + gs_cas_off;
    // In the terrain's own rock: nothing here, and the 2 m level below
    // already knows what to do about rock.
    const bool rock = live ? nf_occ_point(cc) > 0.5f : true;
    if (k < 8u) {
        float w = 0.0f;
        float4 s0 = 0.0f, s1 = 0.0f, s2 = 0.0f, s3 = 0.0f;
        if (live && !rock) nf_cas_src(cc, k, w, s0, s1, s2, s3);
        gs_cas_sw[k] = w;
        gs_cas_src[k][0] = s0;
        gs_cas_src[k][1] = s1;
        gs_cas_src[k][2] = s2;
        gs_cas_src[k][3] = s3;
    }
    GroupMemoryBarrierWithGroupSync();
    float wsum = 0.0f;
    float4 av = 0.0f, ar = 0.0f, ag = 0.0f, ab = 0.0f;
    [unroll] for (uint sp = 0u; sp < 8u; ++sp) {
        wsum += gs_cas_sw[sp];
        av += gs_cas_src[sp][0];
        ar += gs_cas_src[sp][1];
        ag += gs_cas_src[sp][2];
        ab += gs_cas_src[sp][3];
    }
    // No 2 m probe to stand behind it: say nothing rather than guess, and
    // the reader uses the level below.
    const bool ok = live && wsum > 1e-6f;
    const bool settle_j = nf_settle != 0xFFFFFFFFu;
    // THE PROBE'S HISTORY, READ BEFORE ANYTHING IS WRITTEN. Thread 0
    // overwrites the meta at the end, and every thread needs the blend it
    // implies for its OWN bin's moments, so it is taken here while it is
    // still last frame's.
    const float was_valid = live ? u_cas[o4 + 4u].x : 0.0f;
    float ray_dist = kNfCasDepthMax;
    float4 bv = 0.0f, br = 0.0f, bg = 0.0f, bb = 0.0f;
    if (ok) {
        const float inv = 1.0f / wsum;
        av *= inv; ar *= inv; ag *= inv; ab *= inv;
        // This thread's ray: bin k of an 8 x 4 EQUAL-AREA octahedral map,
        // which is equal area because nf_oct_dec maps the unit SQUARE
        // equal-area, so any equal subdivision of the square is one of the
        // sphere.
        // JITTERED BY AN R2 SEQUENCE OVER THE PROBE'S UPDATES, from a
        // hashed start per ray, as the coarse level is -- not fresh random
        // per update, which is the fine probes' rule and is right only
        // because their round robin returns every ~32 frames. This level
        // is traced EVERY frame and accumulates, and an accumulator wants
        // its samples SPREAD rather than independent (ADR-010's own
        // finding, in the opposite direction). Measured on the hut
        // snapshot with the near field carrying the building alone: fresh
        // random gave 1.968 mean |dLuma| a frame and 0.102% of pixels
        // moving more than 20 levels, against the shipping picture's
        // 0.477 and 0.0142%.
        const uint seq = settle_j ? uint(nf_dist.z) + nf_level : nf_live2.y;
        const uint h0 = nf_pcg(i * 9781u + k * 6271u + 1u), h1 = nf_pcg(h0 + 0x9E3779B9u);
        const float2 jit = frac(float2(float(h0 & 0xFFFFu), float(h1 & 0xFFFFu)) / 65536.0f +
                                float(seq) * float2(0.75487766f, 0.56984029f));
        const float3 d = nf_oct_dec((float2(float(k & 7u), float(k >> 3)) + jit) / float2(8.0f, 4.0f));
        const float dw = 4.0f * 3.14159265f / float(kNfCasRays);
        float3 pn, pe;
        const float tp = nf_piece_t(cc, d, pn, pe);
        ray_dist = min(tp, kNfCasDepthMax);   // a miss is "far enough"
        float vis;
        float3 rad;
        if (tp < kBgFar) {
            vis = 0.0f;
            rad = nf_hit(cc + d * tp, d, pn, pe, 1.0f, kNfLightNear, false);
        } else {
            vis = hf_irradiance(av, d) * (1.0f / 3.14159265f);
            rad = float3(hf_irradiance(ar, d), hf_irradiance(ag, d), hf_irradiance(ab, d)) * (1.0f / 3.14159265f);
        }
        const float4 basis = float4(kHfY00, kHfY1 * d) * dw;
        bv = vis * basis;
        br = rad.r * basis;
        bg = rad.g * basis;
        bb = rad.b * basis;
    }
    gs_cas_v[k] = bv;
    gs_cas_r[k] = br;
    gs_cas_g[k] = bg;
    gs_cas_b[k] = bb;
    gs_cas_d[k] = ray_dist;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint hh = uint(kNfCasRays) / 2u; hh > 0u; hh >>= 1u) {
        if (k < hh) {
            gs_cas_v[k] += gs_cas_v[k + hh];
            gs_cas_r[k] += gs_cas_r[k + hh];
            gs_cas_g[k] += gs_cas_g[k + hh];
            gs_cas_b[k] += gs_cas_b[k + hh];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    // THE BLEND, WORKED OUT BY EVERY THREAD, because the moments are stored
    // per bin and only the SH sums belong to thread 0. It reads was_valid
    // rather than the meta, which thread 0 is about to overwrite.
    const bool settle = settle_j;
    float keep;
    if (fresh || was_valid < 0.5f) {
        keep = 0.0f;
    } else if (settle) {
        // ITS OWN COUNT, not nf_settle's. A still has no history to blend
        // into -- it takes the plain mean of its turns so far -- and this
        // level takes TWO turns an iteration where the 2 m probes take one,
        // so the count advances twice as fast. Sharing nf_settle, which
        // strides by kSettleIters a frame, mis-weighted the mean and made
        // a still NOISIER than one turn did: 1.253 mean |dLuma| against
        // 1.137, which is how the mistake showed.
        const float sn = nf_dist.z + float(nf_level);
        keep = min(nf_cas_keep(nf_keep_box), sn / (sn + 1.0f));
    } else if (nf_near_fast(c)) {
        keep = nf_live.y;   // a torch carried in: its bounce must not trail
    } else {
        keep = nf_cas_keep(nf_live.x);   // every live cascade probe is traced every frame
    }
    // TWO BINS TO A FLOAT4, so sixteen threads write them and not
    // thirty-two: two stores into the same structured element clobber each
    // other whole, whichever halves they meant to touch.
    if (ok && k < 16u) {
        const float d0 = gs_cas_d[2u * k], d1 = gs_cas_d[2u * k + 1u];
        const uint di = o4 + uint(kNfCasDepth) + k;
        u_cas[di] = lerp(float4(d0, d0 * d0, d1, d1 * d1), u_cas[di], keep);
    }
    if (k != 0u || !live) return;
    if (!ok) {
        u_cas[o4 + 4u] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    u_cas[o4 + 0u] = lerp(gs_cas_v[0], u_cas[o4 + 0u], keep);
    u_cas[o4 + 1u] = lerp(gs_cas_r[0], u_cas[o4 + 1u], keep);
    u_cas[o4 + 2u] = lerp(gs_cas_g[0], u_cas[o4 + 2u], keep);
    u_cas[o4 + 3u] = lerp(gs_cas_b[0], u_cas[o4 + 3u], keep);
    u_cas[o4 + 4u] = float4(1.0f, gs_cas_off);
}
