// ---------------------------------------------------------------------------
// CAUSTICS (docs/adr-026-water-interaction.md): the sun focused by the waves
// onto whatever lies under the water, as a gain on the DIRECT sun at a point
// below sea level -- so it is drawn by the surface itself (the terrain, its
// rocks), seen from above through the sea and from under it alike, and only
// the sun's own light is focused, which is the physics.
//
// The surface over a point is a lens. A ray down through a surface of slope
// grad h leaves bent by (1 - 1/1.33) of it, so the light reaching a point d
// metres down along the sun came through x + c d grad h, and its intensity
// there is 1 / det(I + c d H), H the surface's curvature where the sun's ray
// crossed it -- from the wakes (wakes.h, t33) and both ripple tiles
// (ocean_detail.h, t32) by central differences. The SHORT ripples (the 7.7 m
// tile, 6 cm to 0.6 m) are what draw the bright web; the long ones bend the
// light too gently over a metre or two of water.
//
// Needs, before it is included: shadow.hlsli (l_caus, l_caus_wake) and
// scan.hlsli (g_scan_samp, wrapping).
// ---------------------------------------------------------------------------
#ifndef ENGINE_CAUSTICS_HLSLI
#define ENGINE_CAUSTICS_HLSLI

#include "engine/render/ocean_spectrum.h"

Texture2DArray<float4> g_caus_ripples : register(t32);   // the ripple tiles: slope x, slope z, J - 1, foam
Texture2DArray<float4> g_caus_wake    : register(t33);   // the wakes: [0] h, dh/dx, dh/dz
Texture2DArray<float4> g_caus_fine    : register(t34);   // ... the fine window's (phase 3), round the player

// The wakes' slopes at xz, faded out before the window's absorbing edge, as
// water.hlsl's wake_at fades them.
float2 caus_wake_slope(float2 xz) {
    if (l_caus_wake.w <= 0.0f) return float2(0.0f, 0.0f);
    const float2 d = abs(xz - l_caus_wake.xy);
    const float f = saturate((0.5f / l_caus_wake.z - 10.0f - max(d.x, d.y)) / 6.0f);
    if (f <= 0.0f) return float2(0.0f, 0.0f);
    return g_caus_wake.SampleLevel(g_scan_samp, float3(xz * l_caus_wake.z, 0.0f), 0).yz * f;
}

// ... and the fine window's, faded before its own edge (1.5 m of sponge).
float2 caus_fine_slope(float2 xz) {
    if (l_caus_fine.w <= 0.0f) return float2(0.0f, 0.0f);
    const float2 d = abs(xz - l_caus_fine.xy);
    const float f = saturate((0.5f / l_caus_fine.z - 2.5f - max(d.x, d.y)) / 1.5f);
    if (f <= 0.0f) return float2(0.0f, 0.0f);
    return g_caus_fine.SampleLevel(g_scan_samp, float3(xz * l_caus_fine.z, 0.0f), 0).yz * f;
}

float2 caus_ripple_slope(float2 xz, int c) {
    return g_caus_ripples.SampleLevel(g_scan_samp, float3(xz / od_tile[c], float(c)), 0).xy;
}

// The gain on the direct sun at `p` (world), the key light towards `l`, a
// pixel `foot` metres across (the short ripples' pattern fades as the pixel
// outgrows it, or it sparkles).
float caustic_gain(float3 p, float3 l, float foot) {
    if (l_caus.w <= 0.0f || l.y <= 0.05f) return 1.0f;
    const float d = l_caus.x - p.y;   // metres under sea level
    if (d <= 0.02f || d >= 8.0f) return 1.0f;
    const float dr = d / l.y;   // along the sun's ray, to where it came through the surface
    const float2 s = p.xz + l.xz * dr;
    const float cd = 0.248f * dr;
    // THE WAKES' curvature, both windows, held under 0.3 of a focus: a wake's
    // waves are smooth and metres long, so where one focuses near the bed it
    // does so over a broad band, which at this sampling drew a saturated
    // neon streak at the gain's cap under a swimmer's wake. Held, its own
    // focusing is at most 1 / (1 - 0.3)^2 = 2x (~3x at `caustics` 1.8): a
    // wake's caustics show as bright moving bands without ever burning. At
    // 0.6 they were still 6x, and the streak stayed.
    float hxx = 0.0f, hzz = 0.0f, hxz = 0.0f;
    {
        const float e = 0.25f;
        const float2 gxp = caus_wake_slope(s + float2(e, 0)), gxm = caus_wake_slope(s - float2(e, 0));
        const float2 gzp = caus_wake_slope(s + float2(0, e)), gzm = caus_wake_slope(s - float2(0, e));
        float wxx = (gxp.x - gxm.x) / (2.0f * e), wzz = (gzp.y - gzm.y) / (2.0f * e);
        float wxz = 0.25f * ((gxp.y - gxm.y) + (gzp.x - gzm.x)) / e;
        if (l_caus_fine.w > 0.0f) {
            const float kf = saturate(2.0f - foot / 0.08f);
            if (kf > 0.0f) {
                const float ef = 0.08f;
                const float2 fxp = caus_fine_slope(s + float2(ef, 0)), fxm = caus_fine_slope(s - float2(ef, 0));
                const float2 fzp = caus_fine_slope(s + float2(0, ef)), fzm = caus_fine_slope(s - float2(0, ef));
                wxx += kf * (fxp.x - fxm.x) / (2.0f * ef);
                wzz += kf * (fzp.y - fzm.y) / (2.0f * ef);
                wxz += kf * 0.25f * ((fxp.y - fxm.y) + (fzp.x - fzm.x)) / ef;
            }
        }
        const float ws = cd * max(max(abs(wxx), abs(wzz)), abs(wxz));
        const float lim = ws > 0.3f ? 0.3f / ws : 1.0f;
        hxx = wxx * lim; hzz = wzz * lim; hxz = wxz * lim;
    }
    // The wind's ripples: l_caus.z is their strength for the wind (none in
    // still air -- no capillary ripples under ~1.2 m/s -- full by ~3.8). The
    // long tile, then the SHORT one, which draws the bright web.
    const float k0 = l_caus.z;
    if (k0 > 0.0f) {
        const float e = 0.25f;
        const float2 gxp = caus_ripple_slope(s + float2(e, 0), 0) * k0, gxm = caus_ripple_slope(s - float2(e, 0), 0) * k0;
        const float2 gzp = caus_ripple_slope(s + float2(0, e), 0) * k0, gzm = caus_ripple_slope(s - float2(0, e), 0) * k0;
        hxx += (gxp.x - gxm.x) / (2.0f * e);
        hzz += (gzp.y - gzm.y) / (2.0f * e);
        hxz += 0.25f * ((gxp.y - gxm.y) + (gzp.x - gzm.x)) / e;
    }
    // At under half its slope: the focusing here is one lens straight over the
    // point, where light really arrives through metres of rippled water, and at
    // the tile's whole curvature (ocean_spectrum.h) the web was a hard net.
    const float k1 = 0.42f * k0 * saturate(2.0f - foot / 0.06f);
    if (k1 > 0.0f) {
        const float e1 = 0.08f;
        const float2 hxp = caus_ripple_slope(s + float2(e1, 0), 1), hxm = caus_ripple_slope(s - float2(e1, 0), 1);
        const float2 hzp = caus_ripple_slope(s + float2(0, e1), 1), hzm = caus_ripple_slope(s - float2(0, e1), 1);
        hxx += k1 * (hxp.x - hxm.x) / (2.0f * e1);
        hzz += k1 * (hzp.y - hzm.y) / (2.0f * e1);
        hxz += k1 * 0.25f * ((hxp.y - hxm.y) + (hzp.x - hzm.x)) / e1;
    }
    const float det = (1.0f + cd * hxx) * (1.0f + cd * hzz) - cd * cd * hxz * hxz;
    // Up to 12x in the focal lines (a real caustic's lines are tens of times
    // the sun's light; 6x left the web dim against an eye kept to the bed).
    const float ci = clamp(1.0f / max(abs(det), 0.07f), 0.2f, 12.0f);
    // From the waterline (a film of water focuses nothing) to 3 m whole,
    // gone by 8 (deep caustics blur away, and the light is mostly spent).
    // `caustics` over 1 strengthens the pattern past the lens's own (a
    // brighter web, darker gaps); the gaps are floored, so the sun is never
    // taken away altogether.
    const float w = l_caus.y * saturate(d / 0.15f) * (1.0f - smoothstep(3.0f, 8.0f, d));
    return max(lerp(1.0f, ci, w), 0.12f);
}

#endif  // ENGINE_CAUSTICS_HLSLI
