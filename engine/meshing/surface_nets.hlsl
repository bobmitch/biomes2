// ---------------------------------------------------------------------------
// GPU surface nets. B2 meshed one chunk; B3 meshes many into slots of a shared
// pool, so the whole resident world is one ExecuteIndirect.
//
// Hand-written per backend, and deliberately NOT in the ADR-001 dialect --
// that ADR excludes kernel code by name, because workgroup memory, atomics and
// barriers are exactly the constructs that would make a small shared dialect
// impossible. It still *includes* the dialect field header, which is the whole
// point of the split: the field is shared, the machinery around it is not.
//
// Naive surface nets rather than dual contouring. One vertex per cell that has
// a sign change, placed at the average of its edge crossings, and a quad for
// every sign-changing edge joining the four cells around it. Dual contouring's
// QEF solve gives sharper creases and needs the Hermite data and a 3x3 solve
// per cell; the design document's terrain is noise, which has no creases to
// preserve, so the solve would cost without buying anything.
// ---------------------------------------------------------------------------

// M1: the real generator. The field function arrives through the ADR-001
// dialect unmodified; real_field.hlsl is the caller's side of the line --
// the spatial indices, which are written per backend.
#include "engine/field/real_field.hlsl"
#include "engine/field/shore.h"

// A chunk OWNS 32 cells; neighbouring chunk origins are 32 voxels apart. It
// MESHES 33, one ghost layer on the high side, because the quad joining its
// last cell to the neighbour's first belongs to neither chunk and leaves a
// one-cell crack otherwise. The ghost vertices duplicate the neighbour's, at
// the same positions from the same field, so the surfaces meet exactly.
//
// LOD changes the voxel SIZE, never these counts -- a coarser level is the
// same 32 cells over more metres, which is what lets one kernel serve every
// level.
static const uint kOwnedCells = 32;
static const uint kCells      = 33;   // owned + one ghost layer
static const uint kCorners    = 34;

cbuffer ChunkConstants : register(b0) {
    float3 chunk_origin;   // world position of corner (0,0,0)
    float  voxel;          // metres per voxel at this LOD
    uint   slot;           // which slot of the pool this chunk owns
    uint   vbase;          // first vertex of the slot
    uint   ibase;          // first index of the slot
    uint   slot_caps;      // vertex cap in the low 16 bits, index cap in the high
    uint   brick_first;    // this chunk's run in the brick header array
    uint   brick_count;
    float  skirt;          // how deep the skirt curtain reaches, in voxels
    uint   pad1;
};

// The edit overlay. Edits live on the LOD 0 lattice whatever LOD is meshing,
// so a coarse chunk point-samples them -- a dug hole aliases at distance
// rather than disappearing.
static const float kEditVoxel = 0.5f;
static const int   kBrickSide = 16;
static const uint  kBrickVoxels = 4096u;
static const uint  kBrickMaskWords = 128u;

struct Vertex {
    float3 pos;
    float3 nrm;
};

RWStructuredBuffer<float>  g_density     : register(u0);   // scratch, kCorners^3
RWStructuredBuffer<uint>   g_cell_vertex : register(u1);   // scratch, kCells^3
RWStructuredBuffer<Vertex> g_vertices    : register(u2);   // pool
RWStructuredBuffer<uint>   g_indices     : register(u3);   // pool
RWStructuredBuffer<uint>   g_counters    : register(u4);   // 2 per slot
RWStructuredBuffer<uint>   g_draw_args   : register(u5);   // 5 per slot
RWStructuredBuffer<float>  g_heights     : register(u6);   // kCorners^2 per slot
RWStructuredBuffer<uint>   g_chunk_flags : register(u7);   // 1 per slot
RWStructuredBuffer<int4>   g_brick_hdr   : register(u8);   // (bx, by, bz, slot)
RWStructuredBuffer<float>  g_brick_den   : register(u9);   // kBrickVoxels per slot
RWStructuredBuffer<uint>   g_brick_mask  : register(u10);  // kBrickMaskWords per slot
// Each vertex's surface material (ADR-004 L1), parallel to g_vertices and
// indexed the same way: (ground, rock), each RGB as sqrt(linear albedo) and
// roughness in A, 8 bits apiece. A separate buffer rather than a wider
// Vertex, so nothing that reads vertices -- physics, the shadow pass, the
// readbacks -- changes stride.
RWStructuredBuffer<uint2>  g_vertex_mat  : register(u21);
// Each vertex's share of every biome's material, 8 bits each, biome index
// order, the seabed after the last biome and v29's RING after that: 12 in
// all, which is what a uint3 holds and why world_gpu.cpp refuses a table
// with more than ten biomes. The terrain shader
// texture-blends by them (scan_library.h); g_vertex_mat keeps the blended
// COLOURS, which lighting reads.
RWStructuredBuffer<uint3>  g_vertex_wts  : register(u22);
static const uint kMaxMaterials = 12u;
// How far past the ring's foot its own rock spills, metres, when there is no
// talus apron: a skirt of scree rather than a line where the cliff meets the
// plain. With v30's apron the share runs the APRON's own length instead --
// the rubble pile IS the scree, and it should wear it.
static const float kWallScree = 7.0f;

// A column with no surface in it. Jolt spells its equivalent
// HeightFieldShapeConstants::cNoCollisionValue; the conversion happens on the
// CPU so this kernel does not have to know about a physics engine.
static const float kNoSurface = 1.0e30f;

uint vertex_cap() { return slot_caps & 0xFFFFu; }
uint index_cap()  { return (slot_caps >> 16) & 0xFFFFu; }

uint corner_index(uint3 c) { return (c.z * kCorners + c.y) * kCorners + c.x; }
uint cell_index(uint3 c)   { return (c.z * kCells   + c.y) * kCells   + c.x; }

float3 corner_world(uint3 c) {
    return chunk_origin + float3(c) * voxel;
}

// Integer floor-divide. The world is centred on the origin (invariant 6) so
// voxel coordinates go negative, and HLSL's integer division truncates toward
// zero -- which would put voxel -1 and voxel 0 in the same brick.
int brick_of(int v) {
    return v >= 0 ? (v / kBrickSide) : -(((-v) + kBrickSide - 1) / kBrickSide);
}

// The player's value at this point, if there is one.
bool edited_density(float3 p, out float out_d) {
    out_d = 0.0f;
    if (brick_count == 0u) return false;

    const int vx = (int)floor(p.x / kEditVoxel);
    const int vy = (int)floor(p.y / kEditVoxel);
    const int vz = (int)floor(p.z / kEditVoxel);
    const int bx = brick_of(vx), by = brick_of(vy), bz = brick_of(vz);

    for (uint i = 0; i < brick_count; ++i) {
        const int4 hdr = g_brick_hdr[brick_first + i];
        if (hdr.x != bx || hdr.y != by || hdr.z != bz) continue;
        const uint lx = (uint)(vx - bx * kBrickSide);
        const uint ly = (uint)(vy - by * kBrickSide);
        const uint lz = (uint)(vz - bz * kBrickSide);
        const uint li = (lz * 16u + ly) * 16u + lx;
        const uint sl = (uint)hdr.w;
        if ((g_brick_mask[sl * kBrickMaskWords + (li >> 5u)] & (1u << (li & 31u))) == 0u) {
            return false;   // the brick exists but has no opinion here
        }
        out_d = g_brick_den[sl * kBrickVoxels + li];
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Pass 0 -- zero this slot's append counters.
//
// A kernel rather than ClearUnorderedAccessViewUint, which needs the UAV in
// both a shader-visible and a non-shader-visible descriptor heap. Two heaps
// and two descriptors to zero eight bytes is not a trade worth making.
// ---------------------------------------------------------------------------
[numthreads(1, 1, 1)]
void cs_clear(uint3 id : SV_DispatchThreadID) {
    g_counters[slot * 2u + 0u] = 0;
    g_counters[slot * 2u + 1u] = 0;
    g_chunk_flags[slot] = 0;
}

// Retire a slot: an all-zero draw is skipped by the command processor, so an
// evicted chunk costs nothing but its place in the indirect argument array.
[numthreads(1, 1, 1)]
void cs_retire(uint3 id : SV_DispatchThreadID) {
    for (uint i = 0; i < 5u; ++i) g_draw_args[slot * 5u + i] = 0;
}

// ---------------------------------------------------------------------------
// Pass 1 -- evaluate the field at every corner.
//
// Stored rather than recomputed because every corner is shared by up to eight
// cells, and the design's field budget is 20 ns a sample. Eight-fold redundant
// evaluation would be the single most expensive mistake available here.
// ---------------------------------------------------------------------------
[numthreads(4, 4, 4)]
void cs_density(uint3 id : SV_DispatchThreadID) {
    if (any(id >= kCorners)) return;
    const float3 p = corner_world(id);
    // The overlay wins where it has a value, because what it stores is
    // absolute. Everywhere else -- which is almost everywhere -- the field
    // answers and nothing was stored at all.
    float e = 0.0f;
    g_density[corner_index(id)] =
        edited_density(p, e) ? e : real_terrain_density(p.x, p.y, p.z, voxel);
}

// The 12 edges of a cell, as pairs of corner indices. Corner bit 0 is x,
// bit 1 is y, bit 2 is z.
static const uint2 kEdges[12] = {
    uint2(0, 1), uint2(2, 3), uint2(4, 5), uint2(6, 7),   // along x
    uint2(0, 2), uint2(1, 3), uint2(4, 6), uint2(5, 7),   // along y
    uint2(0, 4), uint2(1, 5), uint2(2, 6), uint2(3, 7)    // along z
};

uint3 corner_offset(uint i) {
    return uint3(i & 1u, (i >> 1) & 1u, (i >> 2) & 1u);
}

uint3 unit_axis(uint a) {
    return uint3(a == 0u ? 1u : 0u, a == 1u ? 1u : 0u, a == 2u ? 1u : 0u);
}

// Outward normal is MINUS the gradient: density is positive inside rock, so
// the gradient points into the solid. B1 learned this the visible way, by
// lighting the overhang on its underside. Taken from the analytic field rather
// than from the sampled grid so the mesh's shading matches the raymarch it is
// checked against.
float3 field_normal(float3 p) {
    // The arm does NOT scale with the voxel. It used to, at half a voxel,
    // which is 0.25 m at LOD 0 and 32 m at LOD 7 -- and a central difference
    // with a 32 m arm is not a gradient, it is a difference between two
    // unrelated pieces of terrain. Measured by --normal-check against the CPU
    // gradient: 14.8 degrees of mean error at a 64 m voxel, worst 170, and
    // 6.0% of normals pointing more than 90 degrees away from the surface's
    // own. A face lit as though it pointed away from the sun is a black
    // polygon in daylight, and that is exactly what the dark patches on
    // distant terrain were -- not aliased overhangs, which is what they were
    // confidently explained as first.
    //
    // The density function already fades octaves by `voxel`, so the field
    // being sampled here is smooth at coarse levels. A short arm on a smooth
    // field is the correct gradient; a long arm on it is still wrong.
    const float e = min(0.5f * voxel, 0.25f);
    // Six field evaluations in a [loop], not six written out. FXC inlines
    // everything, so six calls were six copies of the whole field, and every
    // generator change grew all six: compiling this kernel took 40 of the 45
    // seconds before the first frame (build/startup.txt). In a loop the field
    // is compiled once. The arithmetic is identical -- 0 + a then + (-b) is
    // exactly a - b in IEEE, and p + (-e) is exactly p - e -- so the normals
    // are bit-for-bit what the unrolled form gave.
    float3 g = float3(0.0f, 0.0f, 0.0f);
    [loop] for (uint k = 0u; k < 6u; ++k) {
        const uint  axis = k >> 1;
        const float s = (k & 1u) != 0u ? -e : e;
        float3 q = p;
        if (axis == 0u) q.x = p.x + s;
        else if (axis == 1u) q.y = p.y + s;
        else q.z = p.z + s;
        const float d = real_terrain_density(q.x, q.y, q.z, voxel);
        const float sd = (k & 1u) != 0u ? -d : d;
        if (axis == 0u) g.x = g.x + sd;
        else if (axis == 1u) g.y = g.y + sd;
        else g.z = g.z + sd;
    }

    // Inside a fully carved cave, layer 6 pins the density at exactly
    // -cave_carve, so over a short arm the field is CONSTANT and the gradient
    // is exactly zero. normalize(0) is NaN, and a NaN normal shades to pure
    // black -- the very thing the old long arm was being blamed for. The long
    // arm never hit this because it reached out of the cave.
    //
    // Widening the arm where the short one finds nothing was the obvious
    // answer and does not fit: field_normal already inlines six whole field
    // evaluations, FXC inlines the lot, and twelve is
    // "error X4505: Sum of temp registers ... exceeds limit of 4096".
    // So: a fixed direction. It is arbitrary, but the surface normal in a
    // saturated void is genuinely undefined, and "up" is deterministic, never
    // NaN, and shades as lit ground rather than as a black hole.
    if (dot(g, g) < 1e-12f) return float3(0.0f, 1.0f, 0.0f);
    return normalize(-g);
}

// ---------------------------------------------------------------------------
// The surface material at (x, z): each biome's material (archetypes.json
// "materials", rows 3 and 4 of g_arch) blended with the weights layer 4
// blends HEIGHTS with -- the same warp, the same four cells, the same
// blend_weight -- so a material boundary sits where the shape changes and
// never cuts across a slope the shape blends smoothly. An ocean cell's share
// goes to the seabed row after the last biome, which is what turns a coast
// sandy. Once per vertex, at mesh time: per pixel it would be a cell search
// for every fragment of a static world.
//
// That share is FADED OUT WITH HEIGHT above sea level (archetypes.json
// seabed.above_sea). The cell weights alone say nothing about altitude, and
// since v18 made the world an archipelago a landmass is rarely a kilometre
// across, so ocean cells sit among the four nearest almost everywhere: at the
// spawn, 41.6 m up under a closed wood, three of the four nearest cells were
// ocean and the ground came out 70% seabed -- birch trunks on a tidal flat.
// A beach is low ground by definition, so height is the honest test, and it
// costs one smoothstep. It moves the vertex WEIGHTS too, so the scans follow
// the colour and the shore stops reaching inland in both.
// ---------------------------------------------------------------------------
uint pack_material(float4 m) {
    const uint4 q = uint4(round(saturate(float4(sqrt(saturate(m.rgb)), m.a)) * 255.0f));
    return q.x | (q.y << 8) | (q.z << 16) | (q.w << 24);
}

uint2 terrain_material(float x, float y, float z, bool dug, out uint3 wts) {
    const float wx = x + w_warp_amp * fbm(x * w_warp_freq, z * w_warp_freq, 2, 2.0f, 0.5f, w_s_wx);
    const float wz = z + w_warp_amp * fbm(x * w_warp_freq, z * w_warp_freq, 2, 2.0f, 0.5f, w_s_wz);
    int4 idx; float4 dist; float d5;
    const int found = cell_nearest4(wx, wz, idx, dist, d5);
    const int ids[4] = {idx.x, idx.y, idx.z, idx.w};
    const float ds[4] = {dist.x, dist.y, dist.z, dist.w};
    float4 ground = 0.0f, rock = 0.0f;
    float wl = 0.0f, wall = 0.0f;
    float acc[kMaxMaterials];
    [unroll] for (uint q = 0u; q < kMaxMaterials; ++q) acc[q] = 0.0f;
    [unroll] for (int k = 0; k < 4; ++k) {
        if (k >= found || ids[k] < 0) continue;
        const float wk = blend_weight(ds[k], ds[0], d5, w_blend_width);
        wall += wk;
        const int b = (int)g_cells[ids[k]].z;
        if (b < 0 || wk <= 0.0f) continue;
        ground += wk * g_arch[b * kArchRows + 3];
        rock += wk * g_arch[b * kArchRows + 4];
        wl += wk;
        acc[min(uint(b), kMaxMaterials - 2u)] += wk;
    }
    const float4 sea_g = g_arch[w_biome_count * kArchRows + 3];
    const float4 sea_r = g_arch[w_biome_count * kArchRows + 4];
    // The seabed's own row 5 (world_gpu.cpp): x full up to this height over
    // sea level, y gone by this one. Below the water it is the seabed and
    // the fade is 1 anyway.
    //
    // A stepped diagonal where the sand met the grass sent an hour into a
    // wander term on this threshold, on the theory that a clean iso-height
    // contour was being quantised by the mesh. It was not: `--pick` on the
    // sand side found all FOUR nearest cells ocean, so the branch below
    // takes the seabed whatever this fade says, and the line is where the
    // fourth cell stops being land. That land had no biome at all, and this
    // fade only made it visible by greening everything round it; v22 gave
    // it one (a cell with any land is a land cell). The wander moved
    // nothing and was removed.
    const float4 sea_h = g_arch[w_biome_count * kArchRows + 5];
    const float beach = 1.0f - wg_smoothstep(sea_h.x, max(sea_h.y, sea_h.x + 0.01f),
                                             y - w_sea_level);
    // Natural ground UNDER the sea is seabed whatever cells lie round it: a
    // bay between land cells kept its meadow's soil two metres down, and its
    // shallows were a neon green. Not where it was dug: a pit's own soil.
    // And it runs up OUT of the sea, as a beach whose top wanders along the
    // shore (engine/field/shore.h).
    const float under = dug ? 0.0f : shore_sand(x, z, y - w_sea_level, sea_h.z, sea_h.w, w_s_wx);
    const float ocean = max((wall > 0.0f ? saturate(1.0f - wl / wall) : 1.0f) * beach, under);
    if (wl > 0.0f) { ground /= wl; rock /= wl; } else { ground = sea_g; rock = sea_r; }
    const float land = wl > 0.0f ? (1.0f - ocean) / wl : 0.0f;

    // v29: THE RING IS MADE OF ITS OWN ROCK, one material row past the
    // seabed's and taken the same way -- a share of the blend rather than a
    // biome anybody stands in. The ring crosses whatever biomes it crosses
    // and wore their rock, which in the start tiers is a pale soil-coloured
    // sandstone; a 280 m cliff should not be made of the meadow it stands
    // in, and no biome can be changed to say so without changing every
    // cliff in it.
    //
    // ONLY ON THE SKIRT, and that is the whole of why the share is shaped
    // this way: 255 m of the ring's 300 m width is dead level plateau, with
    // the biome's own meadow on it, so the share crosses from 0 to 1 over
    // the RIM -- wall_face_carve's own weight, for its own reason. It runs
    // a little PAST the foot, where the terrain's slope rule picks the
    // ground half: scree at the bottom of the cliff, and on its ledges.
    float cliff = 0.0f;
    {
        const WallParams wpar = real_wall_params();
        if (wpar.r_wall_m > 0.0f && wpar.crest_m > 0.0f) {
            const float r_m = sqrt(x * x + z * z);
            const float dn = abs(r_m - wpar.r_wall_m);
            const float scree = (wpar.talus_rise_m > 0.0f && wpar.talus_run_m > 0.0f)
                              ? wpar.talus_run_m * (1.0f + wpar.talus_vary)
                              : kWallScree;
            if (dn < wpar.half_width + wpar.wander_m + scree) {
                const float rw = wall_ring_radius(x, z, r_m, wpar);
                const float dist = abs(r_m - rw);
                const float rim = (1.0f - wpar.taper) * wpar.half_width;
                cliff = wg_smoothstep(rim - kFaceRim, rim + kFaceRim, dist) *
                        (1.0f - wg_smoothstep(wpar.half_width, wpar.half_width + scree, dist));
            }
        }
    }
    const float4 cliff_g = g_arch[(w_biome_count + 1) * kArchRows + 3];
    const float4 cliff_r = g_arch[(w_biome_count + 1) * kArchRows + 4];

    const uint sea   = min(uint(w_biome_count),      kMaxMaterials - 2u);
    const uint stone = min(uint(w_biome_count + 1),  kMaxMaterials - 1u);
    wts = uint3(0u, 0u, 0u);
    [unroll] for (uint m = 0u; m < kMaxMaterials; ++m) {
        float w = acc[m] * land + (m == sea ? ocean : 0.0f);
        w = (m == stone) ? cliff : w * (1.0f - cliff);
        wts[m >> 2] |= uint(saturate(w) * 255.0f + 0.5f) << ((m & 3u) * 8u);
    }
    return uint2(pack_material(lerp(lerp(ground, sea_g, ocean), cliff_g, cliff)),
                 pack_material(lerp(lerp(rock, sea_r, ocean), cliff_r, cliff)));
}

// ---------------------------------------------------------------------------
// Pass 2 -- one vertex per cell that the surface passes through.
// ---------------------------------------------------------------------------
[numthreads(4, 4, 4)]
void cs_vertices(uint3 id : SV_DispatchThreadID) {
    if (any(id >= kCells)) return;
    const uint ci = cell_index(id);
    g_cell_vertex[ci] = 0xFFFFFFFFu;

    float d[8];
    uint  solid = 0;
    [unroll] for (uint i = 0; i < 8; ++i) {
        d[i] = g_density[corner_index(id + corner_offset(i))];
        if (d[i] > 0.0f) solid |= (1u << i);
    }
    // Entirely inside or entirely outside: no surface here.
    if (solid == 0u || solid == 255u) return;

    // Average of the edge crossings. Linear interpolation along each edge is
    // exact for a field that is locally linear and is what makes the surface
    // land between samples instead of on voxel boundaries -- without it this
    // is marching cubes on a grid and looks like Minecraft.
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    uint   n = 0;
    [unroll] for (uint e = 0; e < 12; ++e) {
        const uint a = kEdges[e].x, b = kEdges[e].y;
        const bool sa = (solid & (1u << a)) != 0u;
        const bool sb = (solid & (1u << b)) != 0u;
        if (sa == sb) continue;
        const float da = d[a], db = d[b];
        const float denom = da - db;
        const float t = abs(denom) > 1e-12f ? saturate(da / denom) : 0.5f;
        sum += lerp(float3(corner_offset(a)), float3(corner_offset(b)), t);
        ++n;
    }
    if (n == 0) return;

    const float3 local = sum / float(n);
    float3 world = chunk_origin + (float3(id) + local) * voxel;

    // The skirt, such as it is. Adjacent chunks at DIFFERENT levels put their
    // vertices on different grids, so the two surfaces do not meet exactly and
    // a sliver of sky shows between them. streamer.h has claimed since B3 that
    // "skirts cover it -- see the skirt pass"; there was no skirt pass, and
    // the claim went unchallenged because at five levels the seams were close
    // to the camera and sub-pixel. Eight levels put seven seams in frame and
    // took a ground shot from 71 cracks to 569.
    //
    // Dropping the outermost ring of cells turns each chunk's edge into a
    // downward lip, and two neighbouring lips overlap across their depth
    // whichever way the surfaces disagree. Only X and Z: vertically stacked
    // chunks are always the same level, share a ghost layer and agree exactly,
    // so there is nothing to cover there.
    //
    // Two voxels deep because the coarser neighbour is exactly twice this
    // chunk's voxel and the harness bounds LOD disagreement at one voxel of
    // the coarser level. The lip sits on the ghost ring, which is the cell the
    // neighbour starts at, so the neighbour's own surface covers it.
    //
    // THAT WAS WRONG, and this replaced it. The lip dropped the cells at
    // id == 0 AND id == kCells - 1, and a chunk's ghost cell is its
    // neighbour's cell 0 -- so the one row of vertices two same-LOD
    // neighbours share was dropped by BOTH of them. Nothing covered it: this
    // chunk's quads end at that row and the neighbour's begin there. Every
    // chunk border was a V groove two voxels deep, 1 m at LOD 0 and 8 m at
    // LOD 3, and where it crossed a ridge the silhouette had a V notch cut in
    // it. A/B with the lip at 0 made them disappear (and let 1147 crack
    // pixels through, which is what the lip was for).
    //
    // Same-LOD neighbours need nothing: they compute that shared row from the
    // same densities and weld exactly. The crack is only ever between levels,
    // so the cover is now a real skirt -- EXTRA geometry, never a moved
    // surface vertex. A border cell gets a second vertex two voxels into the
    // solid along -normal (into rock under an overhang too, not just down),
    // and cs_quads hangs a curtain between the two from every mesh-border
    // edge. Every stored surface vertex is now true.
    //
    // The skirt vertex carries its normal at HALF length. Shading normalises,
    // so it looks identical; the CPU tests the length (is_skirt_vertex) to
    // keep the curtain out of physics and out of every check that measures a
    // vertex against the field. Do not normalise vertex normals in a kernel.
    // The analytic field knows nothing of the player's edits, so a dug
    // surface took the UNDUG rock's gradient: ten metres under the ground
    // that is roughly "up" everywhere, and a chamber's ceiling and walls
    // faced into the rock. Shading lit them as such, and DDGI (L6), which
    // reads "ray meets a face from behind" as "this probe is in rock",
    // switched off every probe inside --leak-test's chamber. Where the cell
    // touches an edit, the gradient comes from its own eight corners, which
    // are the edited densities the surface was placed by.
    bool edited = false;
    if (brick_count > 0u) {
        [loop] for (uint k = 0u; k < 8u && !edited; ++k) {
            float ed;
            edited = edited_density(corner_world(id + corner_offset(k)), ed);
        }
    }
    float3 nrm;
    // DUG ground: a vertex the player's edits put more than 0.3 m inside the
    // generated rock. The terrain shader leaves it out of the sea's
    // shoreline (mesh.hlsl's wet band): that band goes by height alone, and a
    // dry pit dug down to sea level wore the swash's damp and its sliding
    // film on its floor -- surf at the bottom of a hole with no water in it.
    // One field call, for edited cells only.
    bool dug = false;
    if (edited) {
        dug = real_terrain_density(world.x, world.y, world.z, voxel) > 0.3f;
        const float3 t = local;
        const float3 g = float3(
            lerp(lerp(d[1] - d[0], d[3] - d[2], t.y), lerp(d[5] - d[4], d[7] - d[6], t.y), t.z),
            lerp(lerp(d[2] - d[0], d[3] - d[1], t.x), lerp(d[6] - d[4], d[7] - d[5], t.x), t.z),
            lerp(lerp(d[4] - d[0], d[5] - d[1], t.x), lerp(d[6] - d[2], d[7] - d[3], t.x), t.y));
        // Density is positive in rock: the outward normal is minus the gradient.
        nrm = dot(g, g) > 1e-12f ? -normalize(g) : float3(0.0f, 1.0f, 0.0f);
    } else {
        nrm = field_normal(world);
    }
    bool border = id.x == 0u || id.x == kCells - 1u ||
                  id.z == 0u || id.z == kCells - 1u;

    // Where the skirt goes (see below): into the rock along -normal, leaning
    // out across the chunk face.
    float3 skirt_pos = world;
    if (border) {
        float3 outward = float3(0.0f, 0.0f, 0.0f);
        if (id.x == 0u) outward.x = -1.0f; else if (id.x == kCells - 1u) outward.x = 1.0f;
        if (id.z == 0u) outward.z = -1.0f; else if (id.z == kCells - 1u) outward.z = 1.0f;
        float3 tang = outward - nrm * dot(outward, nrm);
        tang.y = min(tang.y, 0.0f);
        const float  tl = length(tang);
        const float3 lean = tl > 0.05f ? tang / tl : float3(0.0f, 0.0f, 0.0f);
        const float3 dir = lean * 0.5f - nrm;
        skirt_pos = world + dir * (voxel * skirt);
        // Where the player has dug, the rock a skirt hangs into can be a lip
        // a voxel thick. Undercut, its normal points DOWN and the skirt
        // climbs straight out into the air; thin, the skirt goes through it
        // into the hole beyond. Either way the curtain is in view: the
        // stretched-bark fins and spikes over and in repeatedly dug pits
        // (--dig-burst 60 with --mesh-debug 1: 1427 curtain pixels). An
        // edited border cell keeps its skirt only if it goes down, and its
        // middle and end are not in dug-out air. A LOD seam over dug ground
        // can then show a sliver; coarse levels point-sample the edits and
        // disagree with LOD 0 there anyway.
        if (edited) {
            float ed;
            const float3 mid = world + dir * (0.5f * voxel * skirt);
            if (dir.y > -0.25f ||
                (edited_density(mid, ed) && ed <= 0.0f) ||
                (edited_density(skirt_pos, ed) && ed <= 0.0f)) border = false;
        }
    }
    const uint need = border ? 2u : 1u;

    uint local_slot;
    InterlockedAdd(g_counters[slot * 2u + 0u], need, local_slot);
    if (local_slot + need > vertex_cap()) return;   // slot full; pass 3 drops the quads

    Vertex v;
    v.pos = world;
    v.nrm = nrm;
    g_vertices[vbase + local_slot] = v;
    uint3 wts;
    uint2 mat = terrain_material(world.x, world.y, world.z, dug, wts);
    // The flag rides in the rock roughness byte's lowest bit (mesh.hlsl
    // vs_main masks it off): 1/127 of roughness is not a visible step.
    mat.y = (mat.y & ~(1u << 24)) | (dug ? (1u << 24) : 0u);
    // ... and EDITED -- the cell touches any edit at all, however shallow --
    // in the GROUND byte's: where mesh.hlsl trusts a triangle's own normal
    // over the smoothed one at a dug crease (a cut under 0.3 m is edited
    // but not dug, and its walls streaked just the same).
    mat.x = (mat.x & ~(1u << 24)) | (edited ? (1u << 24) : 0u);
    g_vertex_mat[vbase + local_slot] = mat;
    g_vertex_wts[vbase + local_slot] = wts;
    // Slot-relative, so the draw's BaseVertexLocation does the rebasing and an
    // index never has to be rewritten when a chunk moves slot. Packed: the
    // surface vertex in the low 16 bits, the skirt vertex (or 0xFFFF) in the
    // high 16. A slot holds 4608 vertices, well inside 16 bits.
    uint skirt_slot = 0xFFFFu;
    if (border) {
        // Into the rock AND outward along the surface, across the chunk face.
        // Straight down -normal alone, the curtain is edge-on to anyone
        // looking at a wall face-on, and a steep wall crossed by a LOD border
        // showed the ~1 m strip between the two meshes as a vertical slit of
        // sky: the rough hillside's 49 "pinholes" were one such slit, viewed
        // 15 degrees off the wall's normal. Leaning outward makes the curtain
        // a flange tucked UNDER the neighbour's surface, so it covers the gap
        // whatever the view. Where the surface faces straight out of the face
        // there is no tangent to lean along, and -normal is all there is.
        //
        // The lean never climbs and is one voxel, not two. A full two-voxel
        // lean along the raw tangent stood dark fins up on distant ridges: at
        // a coarse LOD the field normal describes fine relief the mesh does
        // not have, so its tangent can point steeply up, and 16 m along it at
        // an 8 m voxel is a shard against the sky. The gap across a face is
        // at most one COARSE voxel, and both sides lean, so one is enough.
        // A/B on the hillside: undrawn 49 -> 0, visible curtain 2666 -> 3330
        // pixels, and the frame otherwise differs only in distant slivers.
        // (The position is worked out above, before the slot is allocated.)
        Vertex s;
        s.pos = skirt_pos;
        s.nrm = nrm * 0.5f;
        skirt_slot = local_slot + 1u;
        g_vertices[vbase + skirt_slot] = s;
        g_vertex_mat[vbase + skirt_slot] = mat;
        g_vertex_wts[vbase + skirt_slot] = wts;
    }
    g_cell_vertex[ci] = (local_slot & 0xFFFFu) | (skirt_slot << 16);
}

// Is the edge from cell a to cell b on the chunk's outer X/Z boundary -- the
// edge of the mesh, with no quad beyond it in this chunk? c is a cell of the
// same quad off that edge. True when a and b lie on a border face and c is
// one cell inside it.
bool border_side(uint3 a, uint3 b, uint3 c) {
    const uint hi = kCells - 1u;
    if (a.x == b.x && ((a.x == hi && c.x == hi - 1u) || (a.x == 0u && c.x == 1u))) return true;
    if (a.z == b.z && ((a.z == hi && c.z == hi - 1u) || (a.z == 0u && c.z == 1u))) return true;
    return false;
}

// A curtain quad from a mesh-border edge down to its skirt vertices, both
// windings: which side of it faces the viewer depends on which of the two
// LODs at the seam is higher there, so either can be the one seen.
void emit_curtain(uint a, uint b) {
    const uint sa = a >> 16, sb = b >> 16;
    if (sa == 0xFFFFu || sb == 0xFFFFu) return;
    uint base;
    InterlockedAdd(g_counters[slot * 2u + 1u], 12u, base);
    if (base + 12u > index_cap()) return;
    const uint o = ibase + base;
    const uint va = vbase + (a & 0xFFFFu), vb = vbase + (b & 0xFFFFu);
    const uint wa = vbase + sa, wb = vbase + sb;
    g_indices[o + 0] = va; g_indices[o + 1] = vb; g_indices[o + 2]  = wb;
    g_indices[o + 3] = va; g_indices[o + 4] = wb; g_indices[o + 5]  = wa;
    g_indices[o + 6] = va; g_indices[o + 7] = wb; g_indices[o + 8]  = vb;
    g_indices[o + 9] = va; g_indices[o + 10] = wa; g_indices[o + 11] = wb;
}

// ---------------------------------------------------------------------------
// Pass 3 -- a quad per sign-changing edge, joining the four cells around it.
// ---------------------------------------------------------------------------
[numthreads(4, 4, 4)]
void cs_quads(uint3 id : SV_DispatchThreadID) {
    if (any(id >= kCells)) return;
    // An edge's four cells are at -1 in the two axes it does not run along, so
    // the chunk's low faces still have no quads -- those belong to the
    // neighbour, which reaches them with its own ghost layer.
    if (any(id < 1u)) return;

    const float d0 = g_density[corner_index(id)];
    const bool  s0 = d0 > 0.0f;

    [unroll] for (uint axis = 0; axis < 3; ++axis) {
        const uint3 step = unit_axis(axis);
        const bool s1 = g_density[corner_index(id + step)] > 0.0f;
        if (s0 == s1) continue;

        // The two axes the edge does not run along, taken as the CYCLIC
        // successors so that ua x ub = step for every axis. Picking them in a
        // fixed order instead (x,z for the y edge) makes that one case
        // left-handed, which winds its quads backwards -- and because a
        // near-horizontal surface changes sign almost entirely along vertical
        // edges, back-face culling then removes most of the terrain. That is
        // exactly what the first run of B2 looked like.
        const uint3 ua = unit_axis((axis + 1u) % 3u);
        const uint3 ub = unit_axis((axis + 2u) % 3u);

        const uint3 p00 = id - ua - ub, p10 = id - ub, p11 = id, p01 = id - ua;
        const uint k00 = g_cell_vertex[cell_index(p00)];
        const uint k10 = g_cell_vertex[cell_index(p10)];
        const uint k11 = g_cell_vertex[cell_index(p11)];
        const uint k01 = g_cell_vertex[cell_index(p01)];
        // Low 16 bits: the surface vertex (0xFFFF: none). High: the skirt's.
        const uint c00 = k00 & 0xFFFFu, c10 = k10 & 0xFFFFu;
        const uint c11 = k11 & 0xFFFFu, c01 = k01 & 0xFFFFu;
        if (c00 == 0xFFFFu || c10 == 0xFFFFu || c11 == 0xFFFFu || c01 == 0xFFFFu) continue;

        // The skirt: a curtain from each side of this quad that is the edge of
        // the chunk's mesh. A side whose two cells sit on a border face, with
        // the quad's other cells one step inside, has nothing beyond it here.
        if (border_side(p00, p10, p01)) emit_curtain(k00, k10);
        if (border_side(p10, p11, p00)) emit_curtain(k10, k11);
        if (border_side(p11, p01, p10)) emit_curtain(k11, k01);
        if (border_side(p01, p00, p11)) emit_curtain(k01, k00);

        uint base;
        InterlockedAdd(g_counters[slot * 2u + 1u], 6u, base);
        if (base + 6u > index_cap()) return;

        // Wind so the front face is the one on the air side. Which end of the
        // edge is solid decides that, so the two cases are mirrored.
        //
        // The order below was settled by measurement, not by reasoning about
        // handedness, because there are three sign conventions stacked here:
        // the ring's orientation relative to the edge, D3D's y-down viewport,
        // and FrontCounterClockwise. Getting an even number of them wrong
        // looks identical to getting none wrong. The test that decides it is
        // rendering the same chunk with CULL_NONE and with CULL_BACK and
        // comparing the covered pixel count -- equal means every triangle
        // faces the camera, and anything less means some are inverted.
        // ABSOLUTE indices into the pool, not slot-relative.
        //
        // The tidy version of this stores slot-relative indices and lets the
        // draw's BaseVertexLocation rebase them. That relies on SV_VertexID
        // including BaseVertexLocation, which is a property of the input
        // assembler's vertex fetch -- and this shader has no input layout, it
        // reads a StructuredBuffer by SV_VertexID. Every chunk then read slot
        // 0's range, which is empty, so 662,000 triangles collapsed to the
        // origin and the screen was blank while every counter looked right.
        //
        // Adding vbase here costs nothing and depends on no convention. The
        // only consequence is that indices are tied to the slot they were
        // meshed into, which is already true: a chunk is remeshed whenever it
        // becomes resident.
        const uint o = ibase + base;
        const uint v00 = vbase + c00, v10 = vbase + c10;
        const uint v11 = vbase + c11, v01 = vbase + c01;
        if (s0) {
            g_indices[o + 0] = v00; g_indices[o + 1] = v11; g_indices[o + 2] = v10;
            g_indices[o + 3] = v00; g_indices[o + 4] = v01; g_indices[o + 5] = v11;
        } else {
            g_indices[o + 0] = v00; g_indices[o + 1] = v10; g_indices[o + 2] = v11;
            g_indices[o + 3] = v00; g_indices[o + 4] = v11; g_indices[o + 5] = v01;
        }
    }
}

// ---------------------------------------------------------------------------
// Pass 3b -- the surface height of every column, for physics.
//
// Reuses the density grid rather than re-evaluating the field: the same
// samples that produced the mesh produce the shape, so the two cannot
// disagree about where the ground is. A separate CPU evaluation would be a
// second source of truth for the one thing the player stands on.
//
// Highest surface wins. The trivial field has a floating sphere over the
// ground, and a heightfield can only represent one surface per column -- B5's
// MeshShape is where overhangs stop being approximated. Taking the highest
// means a character walks on top of the sphere rather than through it.
// ---------------------------------------------------------------------------
[numthreads(8, 8, 1)]
void cs_heights(uint3 id : SV_DispatchThreadID) {
    if (id.x >= kCorners || id.y >= kCorners) return;

    float h = kNoSurface;
    uint  floors = 0;     // air above, rock below: a surface you can stand on
    uint  ceilings = 0;   // rock above, air below: the underside of something
    // Downwards from the top, and the whole column is walked rather than
    // stopping at the first floor, because what decides whether a heightfield
    // can hold this chunk is the shape of the WHOLE column.
    for (uint j = kCorners - 1u; j >= 1u; --j) {
        const float above = g_density[corner_index(uint3(id.x, j, id.y))];
        const float below = g_density[corner_index(uint3(id.x, j - 1u, id.y))];
        if (above > 0.0f && below <= 0.0f) ++ceilings;
        if (above <= 0.0f && below > 0.0f) {
            ++floors;
            if (floors == 1u) {
                // Linear crossing between the two samples, the same
                // interpolation the mesher uses along an edge. t is the
                // fraction from the SOLID sample (j-1) up to the air sample
                // (j), so the height is measured from j-1, not down from j.
                const float denom = below - above;
                const float t = abs(denom) > 1e-12f ? saturate(below / denom) : 0.5f;
                h = chunk_origin.y + (float(j - 1u) + t) * voxel;
            }
        }
    }
    g_heights[slot * (kCorners * kCorners) + id.y * kCorners + id.x] = h;

    // A heightfield says "rock below one height, air above", so it represents
    // this column exactly only when the column is all air, all rock, or has a
    // single floor and no ceiling.
    //
    // A CEILING is the decisive one, and counting only floors misses it. The
    // underside of the trivial field's floating sphere is rock above air: no
    // floor at all within that chunk, so a floors-only test called the whole
    // world representable and classified 0 of 816 chunks as needing a mesh.
    // It is exactly the case a heightfield fills in solid.
    if (ceilings > 0u || floors > 1u) {
        uint ignored;
        InterlockedAdd(g_chunk_flags[slot], 1u, ignored);
    }
}

// ---------------------------------------------------------------------------
// Pass 4 -- publish this slot's counts as indirect draw arguments.
//
// One thread. This exists so the CPU never has to read a counter back to know
// how much to draw: a readback here would stall the frame, and the design's
// whole streaming story is built on not doing that. With one argument entry
// per slot, the entire resident world is a single ExecuteIndirect.
// ---------------------------------------------------------------------------
[numthreads(1, 1, 1)]
void cs_args(uint3 id : SV_DispatchThreadID) {
    const uint n = min(g_counters[slot * 2u + 1u], index_cap());
    g_draw_args[slot * 5u + 0u] = n;       // IndexCountPerInstance
    g_draw_args[slot * 5u + 1u] = 1;       // InstanceCount
    g_draw_args[slot * 5u + 2u] = ibase;   // StartIndexLocation
    g_draw_args[slot * 5u + 3u] = 0;       // BaseVertexLocation: indices are absolute
    g_draw_args[slot * 5u + 4u] = 0;       // StartInstanceLocation
}
