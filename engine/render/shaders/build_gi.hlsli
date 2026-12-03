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
// AND WHAT THE EMITTERS PUT IN (ADR-010 decision 7, phase 6), one volume
// a level beside the other two: the mean radiance a cell's rays came back
// carrying. All six are adjacent in the heap, so a lit table reaches them
// by a count rather than a shape.
Texture3D<float4> g_build_emit : register(t53);
Texture3D<float4> g_build_emit_fine : register(t54);
// And which way that light came from, packed m * 0.5 + 0.5.
Texture3D<float4> g_build_dir : register(t55);
Texture3D<float4> g_build_dir_fine : register(t56);

// WHERE TO FETCH, in both levels, and how much of the fine one to take.
// Both readers go through it, so the normal bias and the fade cannot
// drift apart -- and they are the two rules this layer has already paid
// to get right.
//
// SAMPLED ONE CELL ALONG THE NORMAL, which is not a fudge: the field's
// cells are in the air and a shaded point is on a wall, so a fetch at the
// surface brackets the cell just inside the room against the cell just
// outside it -- 0.05 against 1.0 -- and a sealed room read 30% open with
// every cell in it correctly at 0.05. A whole cell is the distance that
// guarantees both bracketing cells are on the room's own side of the
// wall, whatever the grid's phase. It is DDGI's normal bias, for the same
// reason. The bias is a cell of WHICHEVER LEVEL is being read, so the
// fine level's is half as long -- worth about two points of the error,
// where its pitch is worth thirty.
//
// Outside the coarse volume nothing is built: the boxes are gathered
// within BuildField::kGather of the camera, well inside the half extent,
// so the edge cells are open and the fetch has nothing to fall off. The
// fine level is faded into the coarse over its own last kBgFade metres,
// so no step slides across a wall as the camera walks; both are estimates
// of the same smooth function, so the blend has nothing to reconcile.
void build_coords(float3 p, float3 n, out float3 uv_c, out bool have_c, out float3 uv_f,
                  out float w_f) {
    const float3 hi = float3(BG_FX, BG_FY, BG_FZ) - 0.5f;
    const float3 g = (p + n * l_build2.w - l_build2.xyz) / l_build2.w;
    have_c = !(any(g < 0.5f) || any(g > hi));
    uv_c = g / float3(BG_FX, BG_FY, BG_FZ);
    uv_f = float3(0.0f, 0.0f, 0.0f);
    w_f = 0.0f;
    if (l_build3.w > 0.0f) {
        const float3 gf = (p + n * l_build3.w - l_build3.xyz) / l_build3.w;
        const float3 hf = float3(BG_GX, BG_GY, BG_GZ) - 0.5f;
        if (!(any(gf < 0.5f) || any(gf > hf))) {
            const float3 edge = min(gf - 0.5f, hf - gf) * l_build3.w;   // metres to the nearest face
            w_f = saturate(min(edge.x, min(edge.y, edge.z)) / kBgFade);
            uv_f = gf / float3(BG_GX, BG_GY, BG_GZ);
        }
    }
}

// 1 under open sky, down to l_build.y inside a sealed room. l_build2 is the
// volume's min corner and its cell size; l_build.z is off (--no-build-gi, or
// nothing built near enough to matter).
float build_enclosure(float3 p, float3 n) {
    if (l_build.z < 0.5f) return 1.0f;
    float3 uv_c, uv_f;
    bool have_c;
    float w_f;
    build_coords(p, n, uv_c, have_c, uv_f, w_f);
    float4 f = float4(1.0f, 0.0f, 0.0f, 0.0f);
    if (have_c) f = g_build_field.SampleLevel(g_gi_linear, uv_c, 0);
    if (w_f > 0.0f) f = lerp(f, g_build_fine.SampleLevel(g_gi_linear, uv_f, 0), w_f);
    return bg_enclosure_at(f.x, f.y, f.z, f.w, n.x, n.y, n.z, l_build.x, l_build.y);
}

// THE IRRADIANCE AN EMISSIVE PIECE PUTS ON A SURFACE, in lux: zero
// everywhere nothing emits, and zero outright when nothing in reach does
// (l_build.w is the gain, which the renderer sets to 0 then rather than
// clear a volume nobody reads). Added to the ambient, never multiplied
// into it -- a lamp is light arriving, not sky being let through, which
// is the whole difference between this and the enclosure above.
float3 build_emissive(float3 p, float3 n) {
    if (l_build.z < 0.5f || l_build.w <= 0.0f) return float3(0.0f, 0.0f, 0.0f);
    float3 uv_c, uv_f;
    bool have_c;
    float w_f;
    build_coords(p, n, uv_c, have_c, uv_f, w_f);
    // THE RADIANCE FIRST, AND THE DIRECTION ONLY IF THERE IS ANY. Six
    // values is four fetches of a four-channel volume, and a lit room
    // filling the screen pays all four on every pixel -- measured at
    // 0.33 ms of a 720p frame, which is most of what this layer costs.
    // Everywhere a lamp does not reach the radiance is zero and the
    // direction means nothing, so two of the four go.
    float3 e = float3(0.0f, 0.0f, 0.0f);
    if (have_c) e = g_build_emit.SampleLevel(g_gi_linear, uv_c, 0).rgb;
    if (w_f > 0.0f) e = lerp(e, g_build_emit_fine.SampleLevel(g_gi_linear, uv_f, 0).rgb, w_f);
    if (dot(e, e) <= 0.0f) return float3(0.0f, 0.0f, 0.0f);
    float3 m = float3(0.0f, 0.0f, 0.0f);
    if (have_c) m = g_build_dir.SampleLevel(g_gi_linear, uv_c, 0).rgb * 2.0f - 1.0f;
    if (w_f > 0.0f)
        m = lerp(m, g_build_dir_fine.SampleLevel(g_gi_linear, uv_f, 0).rgb * 2.0f - 1.0f, w_f);
    return e * (bg_emit_weight(m.x, m.y, m.z, n.x, n.y, n.z) * l_build.w);
}
#endif
