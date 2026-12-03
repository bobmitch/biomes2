// ---------------------------------------------------------------------------
// The building's sky visibility, over a volume of 1 m cells round the camera
// (build_field.h). One thread a cell: the rays of build_gi.h cast against the
// pieces' own oriented boxes, which the lit shaders then read with a single
// trilinear fetch (build_gi.hlsli).
//
// It is cheap enough to run WHOLE every frame -- a thread group with no box
// within reach rejects every one of them once for all sixty-four of its cells
// -- so there is no toroidal store, no incremental fill and no invalidation
// rule to get wrong. A piece placed, a wall knocked down, the camera walking:
// the field is simply rebuilt.
//
// WHAT IT IS NOT IS RE-ESTIMATED (ADR-010 decision 4). Thirty-two rays is a
// Monte Carlo estimate of how open a cell is, and one ray is 1/32 of the sky
// -- about a fifth of a room's entire ambient when the room is dim. Turned
// afresh every frame with nothing accumulating, that made this the noisiest
// thing in the engine indoors: 7.19 mean |dLuma| a frame and 12.9% of pixels
// moving over 20 levels, post-TAA, where the layer off gives 0.09 and 0.005%.
// So each frame's estimate is blended into the PREVIOUS frame's volume. The
// history is a plain index shift, not a resampling: both origins are snapped
// to the cell grid, so a cell's world position lands exactly on a cell of the
// old volume or outside it, and outside it seeds fresh.
// ---------------------------------------------------------------------------
#include "engine/render/build_gi.h"

cbuffer BuildFieldConstants : register(b0) {
    float4 bf_origin;   // the volume's min corner xyz, metres a cell
    float4 bf_prev;     // LAST frame's min corner xyz, 1 if the history is usable
    float4 bf_turn;     // the ray set's turn (cos, sin), the box count, the blend
    float4 bf_misc;     // the largest half extent of any box, then the volume's own shape
    float4 bf_step;     // this frame's phase, the stride, how many emitters
    float4 bf_box[3 * BG_BOXES];
    float4 bf_em[BG_EMITS];   // linear nits rgb, which box (ADR-010 phase 6)
};

Texture3D<float4> g_hist : register(t0);
RWTexture3D<float4> u_field : register(u0);
// What the emitters put in: mean radiance over the ray set, and its own
// history. R11G11B10, so the .w written is thrown away.
Texture3D<float4> g_emit_hist : register(t1);
RWTexture3D<float4> u_emit : register(u1);
// And which way it came from, packed m * 0.5 + 0.5 (build_gi.h).
Texture3D<float4> g_dir_hist : register(t2);
RWTexture3D<float4> u_emit_dir : register(u2);

// WHICH BOXES THIS GROUP CAN SEE AT ALL. A box reaches kBgReach plus its own
// size, about 16 m, which is a seventh of the volume -- so without this six
// cells in seven were reading three float4 out of the constant buffer and
// rejecting them, 80 times each. One bit a box, in INDEX ORDER, because the
// escape below leaves by the first piece that holds the point and a list
// compacted by atomics would not promise which that is.
groupshared uint s_mask[BG_MASK_WORDS];

[numthreads(4, 4, 4)]
void cs_build_field(uint3 id : SV_DispatchThreadID, uint3 gid : SV_GroupID,
                    uint lane : SV_GroupIndex) {
    const int n = int(bf_turn.z);
    // The volume's shape is a CONSTANT, not a #define: one shader fills
    // both levels, which differ only in their cell size and extent.
    const int3 dim = int3(bf_misc.yzw);

    // A FRAME'S SHARE OF THE CELLS, BY THREAD GROUP (ADR-010 phase 4). The
    // fine level's cells are all packed where the pieces are, so nearly
    // every one of them rays against nearly every box; the accumulation is
    // what makes spreading them over frames safe, a cell's answer being
    // already a mean of many.
    //
    // BY GROUP, NOT BY CELL, and the difference is the whole saving:
    // skipping alternate CELLS leaves every wave with active lanes, so the
    // ray loop runs for the wave anyway -- measured at 0.850 -> 0.874 ms,
    // which is nothing. A whole group returns before the barriers, which
    // is legal because the test is uniform across it.
    //
    // Only where the WHOLE group has history: a group the camera has just
    // scrolled in must be estimated, or it would keep whatever the far
    // side of the volume left in it.
    const int stride = int(bf_step.y);
    int3 shift = int3(0, 0, 0);
    if (bf_prev.w >= 0.5f && stride > 1 &&
        ((int(gid.x + gid.y + gid.z) + int(bf_step.x)) % stride) != 0) {   // bf_step.x is the frame
        shift = int3(round((bf_origin.xyz - bf_prev.xyz) / bf_origin.w));
        const int3 glo = int3(gid) * 4 + shift;
        if (!any(glo < 0) && !any(glo + 3 >= dim)) {
            if (!any(int3(id) >= dim)) u_field[id] = g_hist[uint3(int3(id) + shift)];
            return;
        }
    }

    if (lane < uint(BG_MASK_WORDS)) s_mask[lane] = 0u;
    GroupMemoryBarrierWithGroupSync();
    if (n > 0) {
        // The group's own cube, padded by how far a cell's point can be
        // pushed out of it by the escape.
        const float3 gc = bf_origin.xyz + (float3(gid) * 4.0f + 2.0f) * bf_origin.w;
        const float pad = 2.0f * 1.7320508f * bf_origin.w + bf_misc.x + 0.02f;
        for (int b = int(lane); b < n; b += 64) {
            const float4 a = bf_box[3 * b];
            const float4 h = bf_box[3 * b + 1];
            const float3 dw = gc - a.xyz;
            if (bg_box_near(dw.x, dw.y, dw.z, h.x, h.y, h.z, pad))
                InterlockedOr(s_mask[b >> 5], 1u << (uint(b) & 31u));
        }
    }
    GroupMemoryBarrierWithGroupSync();

    if (any(int3(id) >= dim)) return;
    float3 p = bf_origin.xyz + (float3(id) + 0.5f) * bf_origin.w;
    uint any_box = 0u;
    for (int w = 0; w < BG_MASK_WORDS; ++w) any_box |= s_mask[w];
    // Nothing this group can see is open sky, and open sky needs no history:
    // the answer cannot drift, so it is written outright.
    if (n <= 0 || any_box == 0u) { u_field[id] = float4(1.0f, 0.0f, 0.0f, 0.0f); return; }

    // THE HISTORY FIRST, because it decides whether there is any work to do
    // at all. It comes by an exact index shift: both origins are snapped to
    // the cell grid, so the delta is a whole number of cells and this
    // cell's world position is a cell of the old volume or is outside it.
    float4 hist = float4(1.0f, 0.0f, 0.0f, 0.0f);
    bool had = false;
    if (bf_prev.w >= 0.5f) {
        const int3 d = int3(round((bf_origin.xyz - bf_prev.xyz) / bf_origin.w));
        const int3 jj = int3(id) + d;
        if (!any(jj < 0) && !any(jj >= dim)) { hist = g_hist[uint3(jj)]; had = true; }
    }
    // A cell centre inside a piece has every ray hit it, which would read as
    // a sealed room and drag the surface above it dark through the trilinear
    // fetch. Step out of the first piece that holds it, by its nearest face --
    // and then AGAIN, because pieces overlap on purpose and the escaped point
    // can land inside the next one (BG_ESCAPE_PASSES, build_gi.h).
    [loop] for (int ep = 0; ep < BG_ESCAPE_PASSES; ++ep) {
        bool moved = false;
        [loop] for (int e = 0; e < n; ++e) {
            if (!(s_mask[e >> 5] & (1u << (uint(e) & 31u)))) continue;
            const float4 a = bf_box[3 * e];
            const float4 b = bf_box[3 * e + 1];
            const float4 c = bf_box[3 * e + 2];      // (cp, sp, -, -)
            float ex, ey, ez;
            if (bg_escape_box(p.x - a.x, p.y - a.y, p.z - a.z, a.w, b.w, c.x, c.y,
                              b.x, b.y, b.z, ex, ey, ez)) {
                p += float3(ex, ey, ez);
                moved = true;
                break;
            }
        }
        if (!moved) break;
    }

    uint mask = 0u;
    [loop] for (int i = 0; i < n; ++i) {
        if (mask == kBgAll) break;
        if (!(s_mask[i >> 5] & (1u << (uint(i) & 31u)))) continue;
        const float4 a = bf_box[3 * i];      // centre xyz, its cos(yaw)
        const float4 b = bf_box[3 * i + 1];  // TRUE half extents xyz, its sin(yaw)
        const float4 c = bf_box[3 * i + 2];  // its pitch (cos, sin)
        const float3 dw = p - a.xyz;
        mask = bg_box_rays(mask, dw.x, dw.y, dw.z, a.w, b.w, c.x, c.y, b.x, b.y, b.z,
                           bf_turn.x, bf_turn.y);
    }
    // The share that got out, and WHICH WAY the outside is (decision 3).
    float mx, my, mz;
    bg_escape_dir(mask, bf_turn.x, bf_turn.y, mx, my, mz);
    const float4 fresh = float4(bg_open(mask), mx, my, mz);
    u_field[id] = lerp(hist, fresh, had ? bf_turn.w : 1.0f);
}

// ---------------------------------------------------------------------------
// WHAT THE EMITTERS PUT IN (ADR-010 decision 7, phase 6): the same cells,
// the same thirty-two rays and the same accumulation, but a ray that ends
// on an emissive piece comes back carrying its radiance. A lamp therefore
// lights the room it stands in with no entry in the light list and no
// shadow map, and a wall between the two blocks it exactly, because the
// occlusion is the same trace.
//
// A PASS OF ITS OWN, and the reason is registers rather than tidiness.
// This keeps the nearest emitter and its distance for each of the
// thirty-two rays -- sixty-four values a cell, where the fill above keeps
// one mask -- and a shader's register allocation is its worst case
// whatever branch runs, so folding it into cs_build_field would have
// charged every frame near a building for a feature almost no scene uses.
// Dispatched only when something in reach emits, plus the one frame after
// the last one goes away, which is the frame that writes the zeros.
//
// A GROUP WITH NO EMITTER IN REACH WRITES ZERO AND LEAVES, which is nearly
// all of them: a lamp reaches about 16 m of a 64 m volume. Zero is the
// exact answer there, not an estimate, so it is written outright with no
// history -- the fill does the same with open sky.
// ---------------------------------------------------------------------------
groupshared uint s_occ[BG_MASK_WORDS];
groupshared uint s_emit;   // one bit an emitter, so BG_EMITS may not pass 32

[numthreads(4, 4, 4)]
void cs_build_emit(uint3 id : SV_DispatchThreadID, uint3 gid : SV_GroupID,
                   uint lane : SV_GroupIndex) {
    const int n = int(bf_turn.z);
    const int ne = int(bf_step.z);
    const int3 dim = int3(bf_misc.yzw);
    const float3 gc = bf_origin.xyz + (float3(gid) * 4.0f + 2.0f) * bf_origin.w;
    const float pad = 2.0f * 1.7320508f * bf_origin.w + bf_misc.x + 0.02f;

    // A FRAME'S SHARE OF THE GROUPS (BG_EMIT_STRIDE). Unlike the fill's
    // own interleave, which was measured to buy nothing, this pass IS ray
    // work and this is where its cost went: one lamp cost +0.88 ms a
    // frame before the two cuts here. A group that is not its turn copies
    // what it had, by the same exact index shift the estimate uses.
    const int3 dshift = int3(round((bf_origin.xyz - bf_prev.xyz) / bf_origin.w));
    if (bf_prev.w >= 0.5f &&
        ((int(gid.x + gid.y + gid.z) + int(bf_step.x)) % BG_EMIT_STRIDE) != 0) {
        const int3 glo = int3(gid) * 4 + dshift;
        if (!any(glo < 0) && !any(glo + 3 >= dim)) {
            if (!any(int3(id) >= dim)) {
                const uint3 jj = uint3(int3(id) + dshift);
                u_emit[id] = float4(g_emit_hist[jj].rgb, 0.0f);
                u_emit_dir[id] = float4(g_dir_hist[jj].rgb, 0.0f);
            }
            return;
        }
    }

    if (lane < uint(BG_MASK_WORDS)) s_occ[lane] = 0u;
    if (lane == 0u) s_emit = 0u;
    GroupMemoryBarrierWithGroupSync();
    for (int e = int(lane); e < ne; e += 64) {
        const int b = int(bf_em[e].w);
        const float4 a = bf_box[3 * b];
        const float4 h = bf_box[3 * b + 1];
        const float3 dw = gc - a.xyz;
        if (bg_box_near(dw.x, dw.y, dw.z, h.x, h.y, h.z, pad))
            InterlockedOr(s_emit, 1u << uint(e));
    }
    GroupMemoryBarrierWithGroupSync();
    if (s_emit == 0u) {
        if (!any(int3(id) >= dim)) {
            u_emit[id] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            u_emit_dir[id] = float4(0.5f, 0.5f, 0.5f, 0.0f);   // m = 0, from everywhere
        }
        return;
    }
    for (int b2 = int(lane); b2 < n; b2 += 64) {
        const float4 a = bf_box[3 * b2];
        const float4 h = bf_box[3 * b2 + 1];
        const float3 dw = gc - a.xyz;
        if (bg_box_near(dw.x, dw.y, dw.z, h.x, h.y, h.z, pad))
            InterlockedOr(s_occ[b2 >> 5], 1u << (uint(b2) & 31u));
    }
    GroupMemoryBarrierWithGroupSync();
    if (any(int3(id) >= dim)) return;

    float3 p = bf_origin.xyz + (float3(id) + 0.5f) * bf_origin.w;
    // Out of any piece that holds the point, exactly as the fill does it:
    // a cell centre inside a wall would otherwise see that wall from the
    // inside and nothing else.
    [loop] for (int xp = 0; xp < BG_ESCAPE_PASSES; ++xp) {
        bool moved = false;
        [loop] for (int x = 0; x < n; ++x) {
            if (!(s_occ[x >> 5] & (1u << (uint(x) & 31u)))) continue;
            const float4 a = bf_box[3 * x];
            const float4 b = bf_box[3 * x + 1];
            const float4 c = bf_box[3 * x + 2];
            float ex, ey, ez;
            if (bg_escape_box(p.x - a.x, p.y - a.y, p.z - a.z, a.w, b.w, c.x, c.y,
                              b.x, b.y, b.z, ex, ey, ez)) {
                p += float3(ex, ey, ez);
                moved = true;
                break;
            }
        }
        if (!moved) break;
    }

    // THE NEAREST EMITTER ALONG EACH RAY, and then everything that stands
    // in front of it. Two passes rather than one: an emitter is an
    // ordinary occluder too, so the second pass meets it again at exactly
    // its own distance, which kBgAhead is there to forgive.
    float te[BG_RAYS];
    int ei[BG_RAYS];
    [unroll] for (int j0 = 0; j0 < BG_RAYS; ++j0) { te[j0] = kBgFar; ei[j0] = -1; }
    [loop] for (int k = 0; k < ne; ++k) {
        if (!(s_emit & (1u << uint(k)))) continue;
        const int bi = int(bf_em[k].w);
        const float4 a = bf_box[3 * bi];
        const float4 b = bf_box[3 * bi + 1];
        const float4 c = bf_box[3 * bi + 2];
        const float3 dw = p - a.xyz;
        if (!bg_box_in_reach(dw.x, dw.y, dw.z, b.x, b.y, b.z)) continue;
        float ox, oy, oz;
        bg_box_point(dw.x, dw.y, dw.z, a.w, b.w, c.x, c.y, ox, oy, oz);
        [unroll] for (int j = 0; j < BG_RAYS; ++j) {
            float dx, dy, dz;
            bg_box_sray(j, bf_turn.x, bf_turn.y, a.w, b.w, c.x, c.y, dx, dy, dz);
            const float t = bg_ray_t(ox, oy, oz, dx, dy, dz, b.x, b.y, b.z);
            if (t < te[j]) { te[j] = t; ei[j] = k; }
        }
    }
    // NOTHING TO OCCLUDE, WHICH IS MOST CELLS. A square metre of lamp
    // seen from three metres is a fiftieth of the sphere, so most cells
    // in a lit room have no ray on it at all and the loop below -- every
    // box against every live ray, with none of the fill's "all thirty-two
    // are blocked, stop" to get out by -- would run for nothing. It was
    // the whole of this pass's cost: +0.88 ms a frame for one lamp,
    // against a fill that does the same cells for 0.9.
    int live = 0;
    [unroll] for (int jl = 0; jl < BG_RAYS; ++jl) live += ei[jl] >= 0 ? 1 : 0;
    if (live > 0) {
        [loop] for (int i = 0; i < n; ++i) {
            if (!(s_occ[i >> 5] & (1u << (uint(i) & 31u)))) continue;
            const float4 a = bf_box[3 * i];
            const float4 b = bf_box[3 * i + 1];
            const float4 c = bf_box[3 * i + 2];
            const float3 dw = p - a.xyz;
            if (!bg_box_in_reach(dw.x, dw.y, dw.z, b.x, b.y, b.z)) continue;
            float ox, oy, oz;
            bg_box_point(dw.x, dw.y, dw.z, a.w, b.w, c.x, c.y, ox, oy, oz);
            [unroll] for (int j = 0; j < BG_RAYS; ++j) {
                if (ei[j] < 0) continue;
                float dx, dy, dz;
                bg_box_sray(j, bf_turn.x, bf_turn.y, a.w, b.w, c.x, c.y, dx, dy, dz);
                if (bg_ray_t(ox, oy, oz, dx, dy, dz, b.x, b.y, b.z) < te[j] - kBgAhead) ei[j] = -1;
            }
        }
    }
    // The mean radiance, and the mean direction it came FROM, weighted
    // by luminance: a lamp's own colour must not steer the direction,
    // and two lamps of different colours should pull on it by how
    // bright they are.
    float3 acc = float3(0.0f, 0.0f, 0.0f), mdir = float3(0.0f, 0.0f, 0.0f);
    float lum = 0.0f;
    [unroll] for (int j2 = 0; j2 < BG_RAYS; ++j2) {
        if (ei[j2] < 0) continue;
        const float3 e = bf_em[ei[j2]].rgb;
        acc += e;
        // The ray in the WORLD: the set's own turn and nothing else, the
        // frames above being each box's.
        float wx, wy, wz;
        bg_sphere_world(j2, bf_turn.x, bf_turn.y, wx, wy, wz);
        const float l = dot(e, float3(0.2126f, 0.7152f, 0.0722f));
        lum += l;
        mdir += l * float3(wx, wy, wz);
    }
    acc *= kBgEmitMean;
    if (lum > 0.0f) mdir /= lum;

    float3 hist = float3(0.0f, 0.0f, 0.0f), hdir = float3(0.0f, 0.0f, 0.0f);
    bool had = false;
    if (bf_prev.w >= 0.5f) {
        const int3 d = int3(round((bf_origin.xyz - bf_prev.xyz) / bf_origin.w));
        const int3 jj = int3(id) + d;
        if (!any(jj < 0) && !any(jj >= dim)) {
            hist = g_emit_hist[uint3(jj)].rgb;
            hdir = g_dir_hist[uint3(jj)].rgb * 2.0f - 1.0f;
            had = true;
        }
    }
    const float a = had ? bf_turn.w : 1.0f;
    u_emit[id] = float4(lerp(hist, acc, a), 0.0f);
    u_emit_dir[id] = float4(lerp(hdir, mdir, a) * 0.5f + 0.5f, 0.0f);
}
