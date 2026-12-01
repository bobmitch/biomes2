// ---------------------------------------------------------------------------
// The shader's half of the building's sky visibility: the loop over the boxes
// the shadow constants carry. The arithmetic -- the ray set, the slab test,
// what a blocked ray is worth -- is in engine/render/build_gi.h, which the
// CPU compiles too (it evaluates the same scalar once a frame at the camera,
// for the air in a room). Included by shadow.hlsli, after its cbuffer.
// ---------------------------------------------------------------------------
#ifndef ENGINE_BUILD_GI_HLSLI
#define ENGINE_BUILD_GI_HLSLI

#include "engine/render/build_gi.h"

// The ray set's own turn about +y. The rings are kBgTurn apart in azimuth,
// so with a fixed set a room's brightness would STEP as the hut is turned,
// and a doorway would be worth one ray or two depending on which way it
// faced. Jittered per POINT and per frame over the coarsest ring's
// spacing, and resolved by TAA -- the shadow filter's own lesson (a per-texel
// rotation gives blocks wider than TAA's neighbourhood and the history is
// thrown away; a per-pixel one converges).
float build_turn(float3 p) {
    uint h = uint(l_shadow_frame.x) * 0x9E3779B1u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12;
    return float(h & 0xFFFFFFu) * (kBgTurn / 16777216.0f);
}

// 1 under open sky, down to l_build.y inside a sealed room.
float build_enclosure(float3 p) {
    if (l_build.z < 0.5f) return 1.0f;
    const int n = int(l_build.x);
    if (n <= 0) return 1.0f;
    // One test for the whole frame's worth of ground that no piece can
    // reach, in place of the per-box reject run n times on every pixel:
    // l_build.w is the furthest box from the camera plus a ray's reach.
    const float3 dc = p - shadow_cam;
    if (dot(dc, dc) > l_build.w * l_build.w) return 1.0f;
    float ct, st;
    sincos(build_turn(p), st, ct);
    uint mask = 0u;
    // Nearest first, so in a room the walls that enclose it come up before
    // anything else and the break is early.
    [loop] for (int i = 0; i < n; ++i) {
        if (mask == kBgAll) break;
        const float4 a = l_build_box[2 * i];      // centre xyz, its cos(yaw)
        const float4 b = l_build_box[2 * i + 1];  // TRUE half extents xyz, its sin(yaw)
        const float3 dw = p - a.xyz;
        mask = bg_box_rays(mask, dw.x, dw.y, dw.z, a.w, b.w, b.x, b.y, b.z, ct, st);
    }
    return bg_enclosure(mask, l_build.y);
}

#endif
