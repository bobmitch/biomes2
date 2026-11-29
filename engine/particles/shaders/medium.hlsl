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
    // the drain a second, the source column's height, the active-block cap,
    // and how far from the camera a block may be and still be simulated
    float4 g_extra;
    // Up to kMaxEmitters sources: xyz the middle, w the radius; then the
    // density a second and the temperature it holds the air at.
    float4 g_emit[8];
    float4 g_emit2[8];
};

Texture3D<float2>   g_prev   : register(t0);   // density, temperature
// The world, from the near field's own volumes -- the same window, so no
// second addressing scheme (ADR-008 decision 8). The sky distances are
// read through their UAV because that is the state they live in; nothing
// here writes them.
Texture3D<float>    g_occ    : register(t1);   // 1 m occupancy: over 0.5 is rock
Texture2D<float>    g_top    : register(t2);   // the real top surface per column
RWTexture3D<uint>   u_sky    : register(u3);   // metres to the sky by path, 255 none
RWTexture3D<float2> u_cur    : register(u0);
RWStructuredBuffer<uint> u_blocks : register(u1);   // per block: 1 if it holds medium
RWStructuredBuffer<uint> u_list   : register(u2);   // the active blocks, then the indirect args
// A handful of world points the CPU wants the field at: the only way to
// ask this layer a question, since it has no draw call of its own and
// nothing else in the engine can see inside it.
StructuredBuffer<float4> g_probe_in  : register(t3);
RWStructuredBuffer<float4> u_probe_out : register(u4);

static const uint kBlock = 8u;          // cells a side; the sky flood's own brick
static const uint kMaxEmitters = 8u;
// Under this a cell is empty and its block stops being dispatched. Low
// enough that a plume's thin top is not cut off, high enough that a block
// does not stay alive for ever on a rounding error.
static const float kMedEpsilon = 0.002f;
// How fast medium under a ceiling runs along it, in metres a second, FIXED.
// Not a share of the buoyancy it was denied and not a function of its heat:
// this layer is not a fluid solver and does not pretend to be one, and a
// speed derived from a temperature the grid has already diluted away is
// how the spill came to be worth centimetres a second.
//
// A walking pace, and faster is WORSE: at 4 m/s the layer is swept out
// from under the fire before it can build up, and three metres along the
// room went from 0.134 to 0.035. Measured along a dug room at 1.6: 0.53,
// 0.43, 0.13 at one, two and three metres -- the layer attenuates about
// threefold a metre, which is the advection's per-tick loss and is what a
// less diffusive scheme would buy back.
static const float kSpillSpeed = 1.6f;
// ...and how fast a pool that has nowhere to go widens, which is slower:
// medium spreading because it is piled up, not because it is going
// anywhere.
static const float kPoolSpeed = 0.6f;
// A cell counts as BLOCKED when it is rock or very nearly full. The second
// half is what fills a chamber downward instead of only sideways: once the
// layer under the roof is packed, the layer below it is blocked too.
static const float kPacked = 2.6f;
// The flood's "no sky within the reach, or sealed" (sky_access.h kNoSky).
static const float kNoSky = 255.0f;

int3 med_wrap(int3 c) { return ((c % g_dims.xyz) + g_dims.xyz) % g_dims.xyz; }

// --- the world (ADR-008 decision 2's substrate, sampled for this caller) ---
bool med_in_window(int3 cell) {
    const int3 rel = cell - g_origin.xyz;
    return !(any(rel < 0) || any(rel >= g_dims.xyz));
}

// Rock. The occupancy is the ramp cs_nf_occ wrote, and `pt_solid` in
// environment.h is what it MEANS -- shared, not a second threshold.
bool med_solid(int3 cell) {
    if (!med_in_window(cell)) return false;
    return pt_solid(g_occ.Load(int4(med_wrap(cell), 0)) - 0.5f);
}

// How far this air is from the open sky BY PATH (sky_access.h), which is
// the escape route decision 8 rides on: it is already built, already
// threaded and already edit-aware. Rock, and anything outside the window,
// is "no sky" so that nothing is ever sent that way.
float med_sky(int3 cell) {
    if (!med_in_window(cell) || med_solid(cell)) return kNoSky;
    return float(u_sky[med_wrap(cell)] & 0xffu);
}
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
// WHICH WAY IS OUT, for medium that cannot rise: one step down the
// sky-access gradient. Four horizontal neighbours, and the one nearest the
// sky wins; nothing wins if this cell is already the nearest, or if there
// is no sky within the flood's reach at all -- and then the medium simply
// FILLS, which is correct and is a mechanic (smoke yourself out of your
// own cave, then dig a vent).
float3 med_escape(int3 cell) {
    const float here = med_sky(cell);
    if (here >= kNoSky) return float3(0.0f, 0.0f, 0.0f);
    float best = here;
    float3 dir = float3(0.0f, 0.0f, 0.0f);
    const int3 steps[4] = {int3(1, 0, 0), int3(-1, 0, 0), int3(0, 0, 1), int3(0, 0, -1)};
    [unroll] for (int i = 0; i < 4; ++i) {
        const float s = med_sky(cell + steps[i]);
        if (s < best) { best = s; dir = float3(steps[i]); }
    }
    return dir;
}

// ...and when there is no way out -- sealed, or on a plateau in the
// flood's byte distances where no neighbour is strictly nearer the sky --
// the medium POOLS. In a backward advection a pool widens by each cell
// pulling from whichever neighbour has most in it, which is the same thing
// said the other way round. `kNoSky` is decision 8's "it simply fills",
// and that is a mechanic: smoke yourself out of your own cave, then dig a
// vent.
float3 med_spread(int3 cell) {
    // `out` is a KEYWORD in HLSL, and naming a local that is a syntax
    // error with a confusing message about `any`.
    const float3 way = med_escape(cell);
    if (any(way != 0.0f)) return way;   // scaled by kSpillSpeed at the call
    float best = med_load_prev(cell).x;
    float3 dir = float3(0.0f, 0.0f, 0.0f);
    const int3 steps[4] = {int3(1, 0, 0), int3(-1, 0, 0), int3(0, 0, 1), int3(0, 0, -1)};
    [unroll] for (int i = 0; i < 4; ++i) {
        const float d = med_load_prev(cell + steps[i]).x;
        if (d > best) { best = d; dir = float3(steps[i]); }
    }
    return dir * (kPoolSpeed / kSpillSpeed);
}

// A MEDIUM RISES WHILE IT IS THERE; the temperature only says HOW FAST.
// On a 1 m grid a narrow plume loses its heat to the advection's own
// dilution long before it loses it to cooling -- measured, 0.47 at the
// fire and 0.12 two and a half metres up -- so buoyancy taken from the
// temperature alone stalls the plume in mid-air before it ever reaches a
// ceiling, and the whole of decision 8 then never runs. Smoke really is
// lighter than the air until it has mixed, so a floor on the rise is the
// honest fix rather than a fudge.
static const float kRiseFloor = 0.3f;

float3 med_velocity(float3 p, float2 m, int3 cell) {
    // 1. BUOYANCY UP, with the temperature deciding how fast.
    const float up = g_decay.z * max(m.y, kRiseFloor * saturate(m.x));
    float3 v = float3(0.0f, 0.0f, 0.0f);
    // 2. BLOCKED ABOVE? One occupancy fetch. If so the rise becomes a
    //    spread along the ceiling, which is what fills a chamber from the
    //    top down, as real smoke does.
    // 3. ...and the direction of that spread is DOWN THE SKY-ACCESS
    //    GRADIENT, so medium that cannot rise arrives at the way out.
    // THE RISE IS NOT TAKEN AWAY UNDER A CEILING, and getting that wrong
    // is why a plume never reached one. This advection is BACKWARD: a cell
    // does not push its medium on, it PULLS from wherever its own velocity
    // came from. Give the cell under a roof a purely horizontal velocity
    // -- "blocked above, so it spreads instead" -- and it pulls only from
    // its empty neighbours and can never be filled at all. Measured: 2.58,
    // 1.55, 0.75 up the column and then exactly 0.000 in the topmost air
    // cell, every tick, for ever.
    //
    // So the rise always stands, and the roof stops the medium by being
    // ROCK: the cell above is solid, holds nothing, and is written empty.
    // Blocked above only ADDS the run along the ceiling.
    v.y += up;
    // UNDER A ROOF IS A BAND, not one cell. A round tunnel's topmost air
    // cell is a ridge one cell wide with rock either side of it, so a
    // spill that only runs where the cell DIRECTLY above is solid has
    // nowhere to go: every horizontal neighbour is rock. Two cells of
    // headroom is what makes the whole top of a tunnel run along it.
    // The packed test is the other half: once the layer under the roof is
    // full, the layer below it is roofed too, and a chamber fills
    // downward instead of only sideways.
    const bool roofed = med_solid(cell + int3(0, 1, 0)) || med_solid(cell + int3(0, 2, 0)) ||
                        med_load_prev(cell + int3(0, 1, 0)).x >= kPacked;
    if (roofed) v += med_spread(cell) * kSpillSpeed;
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
    // THE BUDGET IS THE LIST. A fire burning in a sealed room would
    // otherwise take the whole window -- 2048 blocks, about 0.9 ms
    // extrapolated from the 45 blocks that cost 0.019 -- so a block beyond
    // the frame's reach is simply not simulated, and the list is capped on
    // top of that. The reach follows the count back (medium.cpp), so what
    // survives is what is nearest the camera: the trample map's rule, that
    // the ORDER is the budget.
    const float3 mid = float3(g_origin.xyz) + float3(b * kBlock) + float3(4.0f, 4.0f, 4.0f);
    const float3 cam = float3(g_origin.xyz) + float3(g_dims.xyz) * 0.5f;
    if (g_extra.w > 0.0f && distance(mid, cam) > g_extra.w) return;
    uint slot;
    InterlockedAdd(u_list[nb], 1u, slot);
    if (slot >= uint(g_extra.z)) return;      // over the cap: not this tick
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
    // ROCK HOLDS NO MEDIUM. A cell inside a wall is empty and stays empty,
    // which is also what stops a plume passing through a ceiling: the cell
    // under the roof can only spread sideways from there.
    //
    // Written as a FLAG and not an early return, because the barriers
    // below have to stay in uniform control flow: a thread leaving here
    // while its neighbours sync is X4026, and the compiler is right.
    const bool rock = med_solid(cell);
    float2 m = float2(0.0f, 0.0f);
    if (!rock) {
        // THE VELOCITY HAS TO EXIST WHERE THE MEDIUM IS NOT YET, or a
        // plume cannot climb at all. Semi-Lagrangian advection asks the
        // ARRIVAL cell how fast it is moving, and here the speed is
        // derived from the medium's own temperature -- so an empty cell
        // over a fire has no temperature, no velocity, backtraces to
        // itself and stays empty for ever. Outdoors it was hidden: the
        // wind is a velocity whether there is smoke or not, so the plume
        // drifted sideways and looked alive. In a tunnel, with the wind
        // sheltered away, the smoke simply sat on the fire at density 2.6
        // and went nowhere.
        //
        // So the drive is the HOTTEST of this cell and its six
        // neighbours: the front of a plume then inherits the speed of
        // what is about to arrive, which is the ordinary upwind answer.
        float2 drive = here;
        const int3 nb[6] = {int3(0, -1, 0), int3(0, 1, 0), int3(1, 0, 0),
                            int3(-1, 0, 0), int3(0, 0, 1), int3(0, 0, -1)};
        [unroll] for (int k = 0; k < 6; ++k) drive = max(drive, med_load_prev(cell + nb[k]));
        float3 v = med_velocity(p, drive, cell);
        // CFL: never step more than a cell, or the fetch skips over what
        // it should have carried and the plume tears.
        const float sp = length(v) * dt;
        if (sp > 1.0f) v *= 1.0f / sp;
        // The backtrace must not reach INTO rock, or the cell beside a
        // wall would be fed from inside it and the plume would thin away
        // wherever it touched one.
        float3 from = p - v * dt;
        if (med_solid(int3(floor(from)))) from = p;
        m = med_sample(from);

        // Cooling and fading, each on its own clock: the smoke outlives
        // the heat by a long way, which is why a plume stops rising long
        // before it stops being there.
        m.y *= exp(-dt / max(g_decay.y, 1e-3f));
        // A BOUNDED LIFETIME. An exponential never reaches zero, so a cell
        // that has ever held smoke holds a little for ever and its block
        // never leaves the list. The subtractive drain is what makes the
        // last of it go in finite time: thin smoke disappears, thick smoke
        // hardly notices.
        m.x = max(0.0f, m.x * exp(-dt / max(g_decay.x, 1e-3f)) - g_extra.x * dt);
        if (m.x < kMedEpsilon) m = float2(0.0f, 0.0f);
    }

    u_cur[uint3(med_wrap(cell))] = m;
    // A block stays on the list ONE FRAME past emptying, because the two
    // buffers alternate: the frame it writes zero here, the other buffer
    // still holds what it had, and a block that stopped being dispatched
    // now would leave that behind to come back when the buffers swap.
    if (m.x >= kMedEpsilon || (!rock && here.x >= kMedEpsilon)) InterlockedOr(gs_any, 1u);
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
    // The box is offset UPWARD, because the column is: a source reaches
    // two metres over the fire and barely below it.
    const int3 cell = int3(floor(at)) + int3(int(id.x), int(id.y), int(id.z % 16u)) - int3(8, 4, 8);
    if (!med_inside(cell, g_origin.xyz)) return;
    if (med_solid(cell)) return;        // a wall is not somewhere smoke starts
    const float3 p = float3(cell) + 0.5f;
    // A SOURCE IS A COLUMN, not a ball. What lifts a fire's plume is
    // entrainment -- the fire dragging air up with it -- and this layer
    // does not model that and is not going to. So the column is INJECTED:
    // a vertical capsule a couple of metres tall, hot at its base and
    // cooling up it, which is the same move phase 3 made when a spark
    // burst gained an emitter radius rather than hoping the simulation
    // would scatter one.
    const float h = g_extra.y;
    const float dy = p.y - at.y;
    const float3 axis = float3(at.x, at.y + clamp(dy, 0.0f, h), at.z);
    const float d = length(p - axis);
    if (d > radius) return;
    // Soft-edged across, so a source is a bed of coals and not a box...
    float w = 1.0f - d / max(radius, 1e-3f);
    // ...and fading up the column, so the top of it hands over to the
    // simulation instead of ending at a line.
    if (dy > 0.0f) w *= 1.0f - 0.65f * saturate(dy / max(h, 1e-3f));
    const float dt = g_step.x;
    const int3 w3 = med_wrap(cell);
    float2 m = u_cur[uint3(w3)];
    m.x = min(m.x + g_emit2[e].x * w * w * dt, 4.0f);
    // The temperature is HELD at the source's, not accumulated: a fire
    // keeps the air over it at its own heat however long it burns, where a
    // sum would run away. It cools up the column, which is what gives the
    // plume somewhere to go.
    m.y = max(m.y, g_emit2[e].y * w * (1.0f - 0.5f * saturate(dy / max(h, 1e-3f))));
    u_cur[uint3(w3)] = m;
    if (m.x >= kMedEpsilon) {
        const uint3 bd = med_block_dims();
        const uint3 bb = uint3(cell - g_origin.xyz) / kBlock;
        u_blocks[bb.x + bd.x * (bb.y + bd.y * bb.z)] = 1u;
    }
}

// --- the probe ---------------------------------------------------------------
// The CPU asking the volume a question. This layer has no draw call, so
// "is there smoke here, and none there" cannot be answered from the screen
// at all; --smoke-test's assertions about the ceiling and the way out are
// these numbers. xyz the world point; the answer is (density, temperature,
// 1 if the point is in rock, the flood's metres to the sky).
[numthreads(16, 1, 1)]
void cs_medium_probe(uint3 id : SV_DispatchThreadID) {
    const float3 p = g_probe_in[id.x].xyz;
    const int3 cell = int3(floor(p));
    float2 m = float2(0.0f, 0.0f);
    if (med_in_window(cell)) m = g_prev.Load(int4(med_wrap(cell), 0));
    u_probe_out[id.x] = float4(m.x, m.y, med_solid(cell) ? 1.0f : 0.0f, med_sky(cell));
}
