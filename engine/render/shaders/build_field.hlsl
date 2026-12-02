// ---------------------------------------------------------------------------
// The building's sky visibility, over a volume of 1 m cells round the camera
// (build_field.h). One thread a cell: the rays of build_gi.h cast against the
// pieces' own oriented boxes, which the lit shaders then read with a single
// trilinear fetch (build_gi.hlsli).
//
// It is cheap enough to run WHOLE every frame -- 131,072 cells, each
// rejecting all 48 boxes in a couple of compares unless a piece is near -- so
// there is no toroidal store, no incremental fill and no invalidation to get
// wrong. A building that moves, a piece placed, the camera walking: the field
// is simply rebuilt.
// ---------------------------------------------------------------------------
#include "engine/render/build_gi.h"

cbuffer BuildFieldConstants : register(b0) {
    float4 bf_origin;   // the volume's min corner xyz, metres a cell
    float4 bf_turn;     // the ray set's turn (cos, sin), the box count, unused
    float4 bf_box[2 * BG_BOXES];
};

RWTexture3D<float> u_field : register(u0);

[numthreads(4, 4, 4)]
void cs_build_field(uint3 id : SV_DispatchThreadID) {
    if (id.x >= uint(BG_FX) || id.y >= uint(BG_FY) || id.z >= uint(BG_FZ)) return;
    const int n = int(bf_turn.z);
    float3 p = bf_origin.xyz + (float3(id) + 0.5f) * bf_origin.w;
    if (n <= 0) { u_field[id] = 1.0f; return; }

    // A cell centre inside a piece has every ray hit it, which would read as
    // a sealed room and drag the surface above it dark through the trilinear
    // fetch. Step out of the first piece that holds it, by its nearest face.
    [loop] for (int e = 0; e < n; ++e) {
        const float4 a = bf_box[2 * e];
        const float4 b = bf_box[2 * e + 1];
        const float3 dw = p - a.xyz;
        if (dot(dw, dw) > dot(b.xyz, b.xyz) + 0.2f) continue;   // its own bounding sphere
        const float ox = dw.x * a.w + dw.z * b.w, oz = -dw.x * b.w + dw.z * a.w;
        float px, py, pz;
        bg_box_escape(ox, dw.y, oz, b.x, b.y, b.z, px, py, pz);
        if (px != 0.0f || py != 0.0f || pz != 0.0f) {
            // Back out of the box's frame.
            p += float3(px * a.w - pz * b.w, py, px * b.w + pz * a.w);
            break;
        }
    }

    uint mask = 0u;
    [loop] for (int i = 0; i < n; ++i) {
        if (mask == kBgAll) break;
        const float4 a = bf_box[2 * i];      // centre xyz, its cos(yaw)
        const float4 b = bf_box[2 * i + 1];  // TRUE half extents xyz, its sin(yaw)
        const float3 dw = p - a.xyz;
        mask = bg_box_rays(mask, dw.x, dw.y, dw.z, a.w, b.w, b.x, b.y, b.z,
                           bf_turn.x, bf_turn.y);
    }
    u_field[id] = bg_open(mask);
}
