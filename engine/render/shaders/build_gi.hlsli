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

Texture3D<float> g_build_field : register(t51);

// 1 under open sky, down to l_build.y inside a sealed room. l_build2 is the
// volume's min corner and its cell size; l_build.z is off (--no-build-gi, or
// nothing built near enough to matter).
//
// SAMPLED ONE CELL ALONG THE NORMAL, which is not a fudge: the field's cells
// are in the air and a shaded point is on a wall, so a fetch at the surface
// brackets the cell just inside the room against the cell just outside it --
// 0.05 against 1.0 -- and a sealed room read 30% open with every cell in it
// correctly at 0.05. A whole cell is the distance that guarantees both
// bracketing cells are on the room's own side of the wall, whatever the
// grid's phase. It is DDGI's normal bias, for the same reason.
float build_enclosure(float3 p, float3 n) {
    if (l_build.z < 0.5f) return 1.0f;
    const float3 g = (p + n * l_build2.w - l_build2.xyz) / l_build2.w;   // cells
    const float3 hi = float3(BG_FX, BG_FY, BG_FZ) - 0.5f;
    // Outside the volume nothing is built: the boxes are gathered within
    // BuildField::kGather of the camera, well inside the half extent, so the
    // edge cells are open and the fetch has nothing to fall off.
    if (any(g < 0.5f) || any(g > hi)) return 1.0f;
    const float open =
        g_build_field.SampleLevel(g_gi_linear, g / float3(BG_FX, BG_FY, BG_FZ), 0);
    return bg_enclosure(open, l_build.y);
}

#endif
