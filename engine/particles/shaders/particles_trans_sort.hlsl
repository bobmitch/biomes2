// ---------------------------------------------------------------------------
// SORTING THE TRANSLUCENT LAYER (docs/adr-013, phase 2, decision 2).
//
// `over` is not commutative, so two overlapping soft elements give the wrong
// answer in the wrong order -- and the wrong answer CHANGES AS THE CAMERA
// MOVES, which reads as flicker rather than as a mistake. The other two
// particle passes dodge the requirement: cutout is alpha-TESTED and writes
// depth, so the depth test sorts per pixel; additive commutes. This one has
// to meet it.
//
// WHY A SORT AND NOT OIT. Weighted-blended OIT buys order independence for
// arbitrary depth complexity and degrades exactly where this layer lives --
// many layers of low-alpha coverage -- for two more targets and a resolve.
// At these counts a sort is EXACT and it is ONE DISPATCH. ADR-008 decision
// 13 could not reason this way because it was looking at a pool of 40,000;
// what changed is ADR-014 making a smoke element large and few.
//
// TWO PASSES, both tiny:
//
//   cs_trans_gather  one thread a pool slot. Live, translucent and in front
//                    of the eye goes in the list with its VIEW DEPTH; dead
//                    slots and the other three draw modes do not. The pool
//                    is a ring with dead slots by design, so this is also
//                    what takes the DRAW from the whole pool (22,600
//                    instances) down to the cap -- phase 2 is cheaper than
//                    phase 1 was, not dearer.
//
//   cs_trans_sort    ONE WORKGROUP, bitonic, in groupshared. That is the
//                    whole reason the cap exists: past a single workgroup a
//                    bitonic sort becomes a multi-dispatch ping-pong, which
//                    is a different and larger piece of work. The cap is a
//                    DECISION, written down, and the loader refuses a table
//                    that could exceed it rather than letting it be
//                    discovered as a glitch.
//
// The list's element 0 is the COUNT; the entries start at 1. The vertex
// shader reads that count itself, so nothing is read back to the CPU and
// the draw needs no ExecuteIndirect: it draws the cap's worth of instances
// and the ones past the count collapse.
// ---------------------------------------------------------------------------
#include "engine/particles/shaders/particle_common.hlsli"
#include "engine/particles/particle_sort.h"

cbuffer SortConstants : register(b0) {
    float3 cam_pos;   float pool_size;
    float3 cam_fwd;   float max_sorted;
};

StructuredBuffer<Particle> g_pool : register(t0);
RWStructuredBuffer<uint2> u_list : register(u0);   // [0].x is the count

// One thread, one store: the count has to be zero before anything
// appends to it. A dispatch of its own rather than thread 0 of the
// gather, which would race with every other thread in it; and not
// ClearUnorderedAccessViewUint, which wants a descriptor heap handle
// this buffer has no reason to own.
[numthreads(1, 1, 1)]
void cs_trans_clear(uint3 id : SV_DispatchThreadID) { u_list[0] = uint2(0u, 0u); }

[numthreads(64, 1, 1)]
void cs_trans_gather(uint3 id : SV_DispatchThreadID) {
    const uint i = id.x;
    // Thread 0 of the first group clears the count before anyone adds to
    // it. A dispatch of its own for one store is not worth a barrier: the
    // CPU zeroes the header instead (particles.cpp), so this pass only
    // ever appends.
    if (i >= uint(pool_size)) return;
    const Particle p = g_pool[i];
    if (p.life <= 0.0f || pt_mode(p.kind) != PT_MODE_TRANSLUCENT) return;
    // VIEW DEPTH, not distance: the sort has to agree with what overlaps on
    // screen, and that is the axis the projection flattens.
    const float z = dot(p.pos - cam_pos, cam_fwd);
    if (z <= 0.0f) return;   // behind the eye; the draw would clip it anyway
    uint slot;
    InterlockedAdd(u_list[0].x, 1u, slot);
    // Past the cap it is COUNTED and not written, so the count says how
    // many there WERE and the shot report can say so. The loader makes
    // this unreachable with the shipping table (the translucent budgets
    // cannot sum past the cap); it is here because "cannot happen" and
    // "is not checked" have been the same sentence in this layer before.
    if (slot < uint(max_sorted)) u_list[1 + slot] = uint2(i, asuint(z));
}

// A bitonic sort of kTransSortN entries in groupshared, DESCENDING by view
// depth, so entry 0 is the FARTHEST and the draw walks back to front.
//
// kTransSortThreads threads for twice as many entries: each thread owns two
// slots, which is the usual arrangement and is why the cap is twice the
// group size rather than equal to it.
groupshared uint2 gs_list[kTransSortN];

[numthreads(kTransSortThreads, 1, 1)]
void cs_trans_sort(uint3 gid : SV_GroupThreadID) {
    const uint t = gid.x;
    const uint count = min(u_list[0].x, uint(max_sorted));
    // Load, PADDING with a key that sorts to the back. The pad's index is
    // ~0u, which the vertex shader would drop anyway, but the count is what
    // actually bounds the draw -- the pad only has to not disturb the order
    // of the real entries.
    for (uint i = t; i < kTransSortN; i += kTransSortThreads)
        gs_list[i] = i < count ? u_list[1 + i] : uint2(0xffffffffu, 0u);
    GroupMemoryBarrierWithGroupSync();

    for (uint k = 2; k <= kTransSortN; k <<= 1) {
        for (uint j = k >> 1; j > 0; j >>= 1) {
            for (uint i2 = t; i2 < kTransSortN; i2 += kTransSortThreads) {
                const uint ixj = i2 ^ j;
                // One side of each pair does the exchange.
                if (ixj > i2) {
                    const uint2 a = gs_list[i2], b = gs_list[ixj];
                    const float ka = asfloat(a.y), kb = asfloat(b.y);
                    // DESCENDING: the farthest first. `up` alternates the
                    // direction per bitonic block, as it must.
                    const bool up = (i2 & k) == 0;
                    const bool swap = up ? (ka < kb) : (ka > kb);
                    if (swap) {
                        gs_list[i2] = b;
                        gs_list[ixj] = a;
                    }
                }
            }
            GroupMemoryBarrierWithGroupSync();
        }
    }

    for (uint i3 = t; i3 < kTransSortN; i3 += kTransSortThreads)
        u_list[1 + i3] = gs_list[i3];
}
