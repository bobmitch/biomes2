// ---------------------------------------------------------------------------
// The BEACH: how much of the ground at (x, z), `above` metres over sea level,
// is the seabed's sand rather than the biome's own soil.
//
// One function for the mesher's material (surface_nets.hlsl), the ground cover
// that thins out over it (foliage.hlsl) and the CPU's copy of that rule
// (FoliageRenderer::grass_at): three ideas of where a beach ends would draw
// grass on sand or a bare meadow. C++ and HLSL, and
// presentation only -- nothing here reaches the golden hash.
//
// Its top WANDERS along the shore between `lo` and `hi` metres over the sea
// (archetypes.json seabed.beach), in bays of ~30 m with a ragged edge a few
// metres deep. A top at one height is a contour line, and a contour is what
// the eye picks out: since v22 a coast was its meadow's soil down to 0.2 m
// UNDER the sea and sand a metre below that, with no beach at all, so land
// met sea along a line.
// ---------------------------------------------------------------------------
#ifndef ENGINE_FIELD_SHORE_H
#define ENGINE_FIELD_SHORE_H

#ifdef __cplusplus
#include "worldgen/shaders/noise.h"
namespace worldgen {
#define SHORE_LOOP
#else
#define SHORE_LOOP [loop]
#endif

WG_FN float shore_corner(int i, int j, uint seed) {
    uint h = uint(i) * 0x8da6b343u ^ uint(j) * 0xd8163841u ^ seed * 0xcb1ab31fu;
    h = (h ^ (h >> 15)) * 0x2c1b3c6du;
    h = h ^ (h >> 13);
    return float(h & 0xFFFFu) * (1.0f / 65535.0f);
}
WG_FN float shore_noise(float x, float z, uint seed) {
    const float fx = floor(x), fz = floor(z);
    float u = x - fx, v = z - fz;
    u = u * u * (3.0f - 2.0f * u);
    v = v * v * (3.0f - 2.0f * v);
    const int i = int(fx), j = int(fz);
    const float a = shore_corner(i, j, seed), b = shore_corner(i + 1, j, seed);
    const float c = shore_corner(i, j + 1, seed), d = shore_corner(i + 1, j + 1, seed);
    return (a + (b - a) * u) * (1.0f - v) + (c + (d - c) * u) * v;
}

WG_FN float shore_sand(float x, float z, float above, float lo, float hi, uint seed) {
    if (above > hi + 0.35f) return 0.0f;
    if (above < -0.6f) return 0.94f;
    // Value noise in a loop, not worldgen's fbm: a third inlined simplex fbm
    // took cs_vertices and cs_bake from seconds to half a minute of FXC.
    float sum = 0.0f, amp = 0.42f, f = 1.0f / 27.0f;
    SHORE_LOOP for (int o = 0; o < 4; o = o + 1) {
        sum = sum + amp * shore_noise(x * f, z * f, seed + uint(o));
        amp = amp * 0.6f;
        f = f * 2.3f;
    }
    float t = 0.5f + 1.9f * (sum - 0.457f);   // the amplitudes' sum is 0.914
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    const float top = lo + (hi - lo) * t;
    // Thinning over most of its own height: the scans' height blend breaks
    // the mix into sand between tussocks rather than a cross-fade.
    return 0.94f * (1.0f - wg_smoothstep(top - 0.6f, top + 0.3f, above));
}

#ifdef __cplusplus
}  // namespace worldgen
#endif

#endif
