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
    float4 bf_step;     // this frame's phase, the stride
    float4 bf_box[3 * BG_BOXES];
};

Texture3D<float4> g_hist : register(t0);
RWTexture3D<float4> u_field : register(u0);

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
        ((int(gid.x + gid.y + gid.z) + int(bf_step.x)) % stride) != 0) {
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
    // fetch. Step out of the first piece that holds it, by its nearest face.
    [loop] for (int e = 0; e < n; ++e) {
        if (!(s_mask[e >> 5] & (1u << (uint(e) & 31u)))) continue;
        const float4 a = bf_box[3 * e];
        const float4 b = bf_box[3 * e + 1];
        const float4 c = bf_box[3 * e + 2];      // (cp, sp, -, -)
        const float3 dw = p - a.xyz;
        if (dot(dw, dw) > dot(b.xyz, b.xyz) + 0.2f) continue;   // its own bounding sphere
        const float yx = dw.x * a.w + dw.z * b.w, yz = -dw.x * b.w + dw.z * a.w;
        float oy = dw.y, oz = yz;
        if (c.y != 0.0f) bg_pitch_in(dw.y, yz, c.x, c.y, oy, oz);
        float px, py, pz;
        bg_box_escape(yx, oy, oz, b.x, b.y, b.z, px, py, pz);
        if (px != 0.0f || py != 0.0f || pz != 0.0f) {
            // Back out of the box's frame: the pitch, then the yaw.
            float qy = py, qz = pz;
            if (c.y != 0.0f) bg_pitch_out(py, pz, c.x, c.y, qy, qz);
            p += float3(px * a.w - qz * b.w, qy, px * b.w + qz * a.w);
            break;
        }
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
