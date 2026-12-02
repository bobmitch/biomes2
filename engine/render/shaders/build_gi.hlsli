// ---------------------------------------------------------------------------
// Reading the building's sky visibility (build_field.h): one trilinear fetch
// of a volume of 1 m cells round the camera. `cs_build_field` fills it from
// the pieces' own oriented boxes; the whole argument, and the arithmetic both
// it and the CPU run, is in build_gi.h.
//
// This replaced casting the rays PER PIXEL, which was the crude version on
// purpose and cost 11.6 ms a frame at 1440p standing in a hut. A fetch also
// fixes what the rays could not: a shaded point sits ON a surface, so every
// ray had to ignore its first 6 cm or every wall occluded itself, which
// brightened a band at the foot of every wall -- a shadow that got LIGHTER
// the nearer it came to the thing casting it. The field's cells are in the
// air and need no such exception.
//
// Included by shadow.hlsli, after its cbuffer and its linear sampler.
// ---------------------------------------------------------------------------
#ifndef ENGINE_BUILD_GI_HLSLI
#define ENGINE_BUILD_GI_HLSLI

#include "engine/render/build_gi.h"

Texture3D<float4> g_build_field : register(t51);
// THE FINE LEVEL (ADR-010 decision 5, phase 4): 0.5 m over a smaller box
// round the camera. The two are adjacent in the heap, so every lit table
// reaches both through the range it already declared for t51.
Texture3D<float4> g_build_fine : register(t52);

// 1 under open sky, down to l_build.y inside a sealed room. l_build2 is the
// volume's min corner and its cell size; l_build.z is off (--no-build-gi, or
// nothing built near enough to matter).
float build_enclosure(float3 p, float3 n) {
    if (l_build.z < 0.5f) return 1.0f;
    // SAMPLED ONE CELL ALONG THE NORMAL, which is not a fudge: the field's
    // cells are in the air and a shaded point is on a wall, so a fetch at
    // the surface brackets the cell just inside the room against the cell
    // just outside it -- 0.05 against 1.0 -- and a sealed room read 30%
    // open with every cell in it correctly at 0.05. A whole cell is the
    // distance that guarantees both bracketing cells are on the room's own
    // side of the wall, whatever the grid's phase. It is DDGI's normal
    // bias, for the same reason. The bias is a cell of WHICHEVER LEVEL is
    // being read, so the fine level's is half as long -- which is worth
    // about two points of the error, where its pitch is worth thirty.
    const float3 hi = float3(BG_FX, BG_FY, BG_FZ) - 0.5f;
    const float3 g = (p + n * l_build2.w - l_build2.xyz) / l_build2.w;
    float4 f = float4(1.0f, 0.0f, 0.0f, 0.0f);
    // Outside the volume nothing is built: the boxes are gathered within
    // BuildField::kGather of the camera, well inside the half extent, so the
    // edge cells are open and the fetch has nothing to fall off.
    if (!(any(g < 0.5f) || any(g > hi)))
        f = g_build_field.SampleLevel(g_gi_linear, g / float3(BG_FX, BG_FY, BG_FZ), 0);
    // The fine level where it reaches, faded into the coarse over its own
    // last kBgFade metres so no step slides across a wall as the camera
    // walks. Both are estimates of the same smooth function, so the blend
    // has nothing to reconcile.
    if (l_build3.w > 0.0f) {
        const float3 gf = (p + n * l_build3.w - l_build3.xyz) / l_build3.w;
        const float3 hf = float3(BG_GX, BG_GY, BG_GZ) - 0.5f;
        if (!(any(gf < 0.5f) || any(gf > hf))) {
            const float4 ff =
                g_build_fine.SampleLevel(g_gi_linear, gf / float3(BG_GX, BG_GY, BG_GZ), 0);
            const float3 edge = min(gf - 0.5f, hf - gf) * l_build3.w;   // metres to the nearest face
            const float w = saturate(min(edge.x, min(edge.y, edge.z)) / kBgFade);
            f = lerp(f, ff, w);
        }
    }
    return bg_enclosure_at(f.x, f.y, f.z, f.w, n.x, n.y, n.z, l_build.x, l_build.y);
}
#endif
