// ---------------------------------------------------------------------------
// Layer D, media (ADR-008 phase 6, decision 6): smoke first, but steam, gas
// and a dust cloud in a collapsing cave are the same code with different
// numbers -- which is why nothing here is named for smoke.
//
// WHAT IS STORED is density and temperature on a 1 m grid round the camera,
// toroidal like the near field's occupancy and sharing its window exactly,
// so phase 7's walls and escape routes will line up with it cell for cell
// without a second addressing scheme.
//
// THE VELOCITY IS DERIVED, NOT SOLVED. There is no pressure projection and
// no fluid simulation: buoyancy follows temperature, the wind carries it,
// and a little swirl keeps a plume from being a cylinder. The behaviour the
// design asks for is "rise, then fill, then find the way out", and the
// third part is a flood that already exists (phase 7). A solver would also
// have to be told about walls the occupancy volume already describes.
//
// ADVECTION is semi-Lagrangian: one backtrace, one trilinear fetch,
// CFL-clamped to a cell. The fetch is written out by hand rather than left
// to a sampler because the store is toroidal and the window has an EDGE: a
// corner outside it contributes nothing, which fades the medium out at the
// boundary instead of wrapping it round to the far side.
//
// SPARSITY IS IN THE DISPATCH, NOT THE STORE. The design asks for sparse 8 m
// blocks; the store is 4 MB dense, which is cheaper than any allocator and
// not worth saving, but the WORK is what matters and that is per block: a
// block with nothing in it, and no neighbour with anything, is never
// dispatched, so a world with no fire in it costs two tiny passes.
// ---------------------------------------------------------------------------
#include "engine/particles/environment.h"

cbuffer MediumConstants : register(b0) {
    int4   g_origin;       // the window's origin voxel, w: emitters this frame
    int4   g_prev_origin;  // ...and last frame's, for the backtrace's fetch
    int4   g_dims;         // the volume's size in cells, w: unused
    float4 g_step;         // dt, the clock, the wind's direction x and y
    float4 g_wind;         // wind m/s, gust, drift x, drift z
    float4 g_decay;        // density e-folding s, temperature e-folding s, buoyancy, swirl
    // Up to kMaxEmitters sources: xyz the middle, w the radius; then the
    // density a second and the temperature it holds the air at.
    float4 g_emit[8];
    float4 g_emit2[8];
};

Texture3D<float2>   g_prev   : register(t0);   // density, temperature
RWTexture3D<float2> u_cur    : register(u0);
RWStructuredBuffer<uint> u_blocks : register(u1);   // per block: 1 if it holds medium
RWStructuredBuffer<uint> u_list   : register(u2);   // the active blocks, then the indirect args

static const uint kBlock = 8u;          // cells a side; the sky flood's own brick
static const uint kMaxEmitters = 8u;
// Under this a cell is empty and its block stops being dispatched. Low
// enough that a plume's thin top is not cut off, high enough that a block
// does not stay alive for ever on a rounding error.
static const float kMedEpsilon = 0.002f;

int3 med_wrap(int3 c) { return ((c % g_dims.xyz) + g_dims.xyz) % g_dims.xyz; }
uint3 med_block_dims() { return uint3(g_dims.xyz) / kBlock; }

bool med_inside(int3 cell, int3 origin) {
    const int3 rel = cell - origin;
    return !(any(rel < 0) || any(rel >= g_dims.xyz));
}

float2 med_load_prev(int3 cell) {
    if (!med_inside(cell, g_prev_origin.xyz)) return float2(0.0f, 0.0f);
    return g_prev.Load(int4(med_wrap(cell), 0));
}

// The previous frame's field at a world point, trilinear, with the window's
// edge handled rather than wrapped: a corner outside it weighs nothing, so
// the medium fades out at the boundary. Cell c holds the value at c + 0.5.
float2 med_sample(float3 p) {
    const float3 f = p - 0.5f;
    const int3 b = int3(floor(f));
    const float3 t = f - float3(b);
    float2 acc = float2(0.0f, 0.0f);
    [unroll] for (int i = 0; i < 8; ++i) {
        const int3 o = int3(i & 1, (i >> 1) & 1, (i >> 2) & 1);
        const float3 w3 = float3(o.x ? t.x : 1.0f - t.x,
                                 o.y ? t.y : 1.0f - t.y,
                                 o.z ? t.z : 1.0f - t.z);
        acc += (w3.x * w3.y * w3.z) * med_load_prev(b + o);
    }
    return acc;
}

// The air's own motion plus what being hot does to it. Buoyancy goes with
// TEMPERATURE, not with density, so a plume leaves the fire fast and idles
// at its top -- which is most of what makes smoke read as smoke rather than
// as a rising column of fog.
float3 med_velocity(float3 p, float2 m) {
    float3 v = float3(0.0f, g_decay.z * m.y, 0.0f);
    // The wind everything else in the engine bends in, at this point, with
    // its gust: `wind.h` through the substrate, never a second copy.
    const float g = wind_gust_at(p.x, p.z, g_step.z, g_step.w, g_wind.y,
                                 g_wind.z, g_wind.w, g_step.y);
    v.x += g_step.z * g_wind.x * g;
    v.z += g_step.w * g_wind.x * g;
    // A SWIRL, scaled by how hot the cell is: a plume that only rises and
    // drifts is a cylinder leaning over. Cheap and periodic rather than a
    // curl of noise, because what is wanted is a wobble, not turbulence.
    const float t = g_step.y;
    const float s = g_decay.w * m.y;
    v.x += s * sin(p.y * 0.73f + t * 0.60f + p.z * 0.31f);
    v.z += s * cos(p.y * 0.61f - t * 0.52f + p.x * 0.27f);
    v.y += 0.25f * s * sin(p.x * 0.41f + p.z * 0.37f - t * 0.44f);
    return v;
}

// --- the active list --------------------------------------------------------
// The counter, cleared before anything can add to it. Its slot IS the
// indirect dispatch's ThreadGroupCountX, so the args need no second pass.
[numthreads(1, 1, 1)]
void cs_medium_begin() {
    const uint3 bd = med_block_dims();
    const uint nb = bd.x * bd.y * bd.z;
    u_list[nb] = 0u;
    u_list[nb + 1u] = 1u;
    u_list[nb + 2u] = 1u;
}

// One thread per block: a block is dispatched if it, or any neighbour, held
// medium last frame. The DILATION is what lets a plume grow into empty
// blocks -- without it the medium would only ever advect where it already
// was. A block the window has just scrolled over is dispatched too, because
// its texels still hold whatever stood at the far edge: the advect pass
// then reads outside the previous window, gets nothing, and writes it clean.
[numthreads(64, 1, 1)]
void cs_medium_list(uint3 id : SV_DispatchThreadID) {
    const uint3 bd = med_block_dims();
    const uint nb = bd.x * bd.y * bd.z;
    if (id.x >= nb) return;
    const uint3 b = uint3(id.x % bd.x, (id.x / bd.x) % bd.y, id.x / (bd.x * bd.y));
    bool live = false;
    [loop] for (int dz = -1; dz <= 1; ++dz)
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const int3 n = int3(b) + int3(dx, dy, dz);
                if (n.x < 0 || n.y < 0 || n.z < 0 ||
                    n.x >= int(bd.x) || n.y >= int(bd.y) || n.z >= int(bd.z))
                    continue;
                if (u_blocks[uint(n.x) + bd.x * (uint(n.y) + bd.y * uint(n.z))] != 0u) live = true;
            }
    if (!live) {
        // Newly scrolled in? Its first and last cells decide it.
        const int3 lo = g_origin.xyz + int3(b * kBlock);
        const int3 hi = lo + int3(kBlock - 1u, kBlock - 1u, kBlock - 1u);
        if (!med_inside(lo, g_prev_origin.xyz) || !med_inside(hi, g_prev_origin.xyz)) live = true;
    }
    if (!live) return;
    uint slot;
    InterlockedAdd(u_list[nb], 1u, slot);
    if (slot < nb) u_list[slot] = id.x;
}

// The flags, wiped once the list has been built from them. The advect pass
// writes the new ones.
[numthreads(64, 1, 1)]
void cs_medium_clear(uint3 id : SV_DispatchThreadID) {
    const uint3 bd = med_block_dims();
    if (id.x < bd.x * bd.y * bd.z) u_blocks[id.x] = 0u;
}

// Both buffers, wiped at startup: nothing else ever writes a cell no block
// has claimed, so they have to start empty.
[numthreads(4, 4, 4)]
void cs_medium_wipe(uint3 id : SV_DispatchThreadID) {
    if (any(int3(id) >= g_dims.xyz)) return;
    u_cur[id] = float2(0.0f, 0.0f);
}

// --- advection --------------------------------------------------------------
groupshared uint gs_any;

[numthreads(kBlock, kBlock, kBlock)]
void cs_medium_advect(uint3 gid : SV_GroupID, uint3 lid : SV_GroupThreadID, uint li : SV_GroupIndex) {
    if (li == 0u) gs_any = 0u;
    GroupMemoryBarrierWithGroupSync();

    const uint3 bd = med_block_dims();
    const uint bi = u_list[gid.x];
    const uint3 b = uint3(bi % bd.x, (bi / bd.x) % bd.y, bi / (bd.x * bd.y));
    const int3 cell = g_origin.xyz + int3(b * kBlock + lid);
    const float3 p = float3(cell) + 0.5f;

    // The field here, as it was. The velocity needs a temperature and the
    // only one to hand is the arrival point's -- the ordinary
    // semi-Lagrangian compromise, and at a metre and a sixtieth of a second
    // the error is well under a cell.
    const float2 here = med_load_prev(cell);
    const float dt = g_step.x;
    float3 v = med_velocity(p, here);
    // CFL: never step more than a cell, or the fetch skips over what it
    // should have carried and the plume tears.
    const float sp = length(v) * dt;
    if (sp > 1.0f) v *= 1.0f / sp;
    float2 m = med_sample(p - v * dt);

    // Cooling and fading, each on its own clock: the smoke outlives the
    // heat by a long way, which is why a plume stops rising long before it
    // stops being there.
    m.y *= exp(-dt / max(g_decay.y, 1e-3f));
    m.x *= exp(-dt / max(g_decay.x, 1e-3f));
    if (m.x < kMedEpsilon) m = float2(0.0f, 0.0f);

    u_cur[uint3(med_wrap(cell))] = m;
    // A block stays on the list ONE FRAME past emptying, because the two
    // buffers alternate: the frame it writes zero here, the other buffer
    // still holds what it had, and a block that stopped being dispatched
    // now would leave that behind to come back when the buffers swap.
    if (m.x >= kMedEpsilon || here.x >= kMedEpsilon) InterlockedOr(gs_any, 1u);
    GroupMemoryBarrierWithGroupSync();
    if (li == 0u && gs_any != 0u) u_blocks[bi] = 1u;
}

// --- the sources ------------------------------------------------------------
// After the advection and into the frame's OWN buffer, so what is put in
// now is carried next frame rather than this one. One 16 m box a source.
[numthreads(4, 4, 4)]
void cs_medium_emit(uint3 id : SV_DispatchThreadID) {
    const uint e = id.z / 16u;
    if (e >= uint(g_origin.w)) return;
    const float3 at = g_emit[e].xyz;
    const float radius = g_emit[e].w;
    const int3 cell = int3(floor(at)) + int3(int(id.x), int(id.y), int(id.z % 16u)) - int3(8, 8, 8);
    if (!med_inside(cell, g_origin.xyz)) return;
    const float3 p = float3(cell) + 0.5f;
    const float d = length(p - at);
    if (d > radius) return;
    // Soft-edged, so a source is a bed of coals and not a cube.
    const float w = 1.0f - d / max(radius, 1e-3f);
    const float dt = g_step.x;
    const int3 w3 = med_wrap(cell);
    float2 m = u_cur[uint3(w3)];
    m.x = min(m.x + g_emit2[e].x * w * w * dt, 4.0f);
    // The temperature is HELD at the source's, not accumulated: a fire
    // keeps the air over it at its own heat however long it burns, where a
    // sum would run away.
    m.y = max(m.y, g_emit2[e].y * w);
    u_cur[uint3(w3)] = m;
    if (m.x >= kMedEpsilon) {
        const uint3 bd = med_block_dims();
        const uint3 bb = uint3(cell - g_origin.xyz) / kBlock;
        u_blocks[bb.x + bd.x * (bb.y + bd.y * bb.z)] = 1u;
    }
}
