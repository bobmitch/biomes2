// ---------------------------------------------------------------------------
// The sky and the air between the eye and a surface (ADR-004 L2, L4), for
// every pass that composites over the scene: post.hlsl's cs_composite, and
// the sea (water.hlsl), which draws after it.
//
// The includer declares, by these names:
//   g_skyview (Texture2D), g_ap and g_fog (Texture3D), samplers g_linear and
//   g_wrap_u; and in its constants cam_alt_km, sky_sun_dir, sky_moon_dir,
//   sun_disk, moon_disk, far_plane, fog_on, fog_near, fog_log_ratio, and the
//   height fog's hfog_a, hfog_b, hfog_c (below).
// and includes engine/render/atmosphere.h and lighting_units.h first.
// ---------------------------------------------------------------------------
#ifndef HAZE_HLSLI
#define HAZE_HLSLI

// The sky along a direction from the sky-view table alone, no disks: what a
// rough reflection sees, where the sun's own glint is drawn separately.
float3 sky_view_at(float3 d) {
    float u, v;
    atm_sky_uv(d, kAtmGround + cam_alt_km, u, v);
    return g_skyview.SampleLevel(g_wrap_u, float2(u, v), 0).rgb;
}

// The sky along a direction: the sky-view table, then the sun's disk, limb
// darkened, and the moon's.
float3 sky_at(float3 d, bool night) {   // night: a literal; by day the moon is under the ground
    float3 c = sky_view_at(d);
    const float r_sun = 0.2667f * 0.0174533f, r_moon = 0.259f * 0.0174533f;
    // The angle to each centre, from the chord: acos is too coarse this
    // close to 1 in single precision.
    const float a_sun = 2.0f * asin(saturate(0.5f * length(d - sky_sun_dir)));
    const float a_moon = 2.0f * asin(saturate(0.5f * length(d - sky_moon_dir)));
    if (a_sun < r_sun) {
        const float t = a_sun / r_sun;
        c += sun_disk * (1.0f - 0.6f * (1.0f - sqrt(max(0.0f, 1.0f - t * t))));
    }
    // The moon: twice its real width, which is how large it LOOKS, and with
    // its seas on it. Its true radiance is some 3,000 nits against a night
    // sky of a hundredth, a clipped white dot at any exposure the night is
    // seen at; it is held a few stops over the eye's grey instead, and rises
    // with a brighter sky behind it so a dusk moon still shows.
    if (night && a_moon < 2.0f * r_moon) {
        const float3 up = abs(sky_moon_dir.y) > 0.99f ? float3(1, 0, 0) : float3(0, 1, 0);
        const float3 mx = normalize(cross(up, sky_moon_dir)), my = cross(sky_moon_dir, mx);
        const float2 q = float2(dot(d, mx), dot(d, my)) / (2.0f * r_moon);
        const float r2 = dot(q, q);
        float seas = 0.0f;
        {
            // A few soft dark plains, placed by hand: the face everyone knows.
            const float4 m[7] = {float4(-0.38f, 0.42f, 0.30f, 1.0f), float4(0.08f, 0.44f, 0.19f, 0.9f), float4(0.32f, 0.22f, 0.21f, 1.0f),
                                 float4(0.52f, 0.02f, 0.17f, 0.8f), float4(-0.52f, 0.02f, 0.30f, 0.8f), float4(-0.22f, -0.32f, 0.20f, 0.7f),
                                 float4(0.62f, 0.36f, 0.10f, 0.9f)};
            [unroll] for (int k = 0; k < 7; ++k) {
                const float2 e = q - m[k].xy;
                seas = max(seas, m[k].w * (1.0f - smoothstep(0.55f, 1.25f, length(e) / m[k].z)));
            }
        }
        const float face = (1.0f - 0.45f * seas) * (0.82f + 0.18f * sqrt(saturate(1.0f - r2)));
        const float lum = dot(c, float3(0.2126f, 0.7152f, 0.0722f));
        const float3 tint = moon_disk / max(max(moon_disk.r, max(moon_disk.g, moon_disk.b)), 1e-6f);
        c += tint * min(moon_disk, (1.6f + 3.0f * lum).xxx) * (face * (1.0f - smoothstep(0.93f, 1.0f, sqrt(r2))));
    }
    return min(c, kSceneMaxNits);
}

// The haze between the camera and a point `dist` metres away along this
// pixel's ray: (in-scattered light, transmittance). The volume's slice k ends
// at far * ((k + 1) / 32)^2 (atmosphere.hlsl); nearer than slice 0 fades
// from nothing.
float4 aerial(float2 uv, float dist) {
    const float w = sqrt(saturate(dist / far_plane)) * 32.0f - 1.0f;
    float4 s = g_ap.SampleLevel(g_linear, float3(uv, (max(w, 0.0f) + 0.5f) / 32.0f), 0);
    if (w < 0.0f) {
        const float f = w + 1.0f;
        s = float4(s.rgb * f, lerp(1.0f, s.a, f));
    }
    return s;
}

// The mist between the eye and view depth z (L4). Slice s of the volume holds
// what has accumulated by the FAR side of the slice, view depth
// near * e^((s + 1) / 128 * ln(far / near)); nearer than slice 0's far side
// fades from nothing.
float4 mist(float2 uv, float z) {
    if (fog_on < 0.5f) return float4(0.0f, 0.0f, 0.0f, 1.0f);
    const float n = 128.0f;
    const float z1 = fog_near * exp(fog_log_ratio / n);
    if (z <= z1) {
        const float4 s0 = g_fog.SampleLevel(g_linear, float3(uv, 0.5f / n), 0);
        const float f = saturate(z / z1);
        return float4(s0.rgb * f, lerp(1.0f, s0.a, f));
    }
    const float w = log(z / fog_near) / fog_log_ratio * n;
    return g_fog.SampleLevel(g_linear, float3(uv, saturate((w - 0.5f) / n)), 0);
}

// --- The exploration fog: layered HEIGHT fog -------------------------------------
//
// What limits how far the land can be seen. Three layers whose extinction
// falls off exponentially with ALTITUDE above a base (sea level), not with
// height above the local ground: from the lowland every near-horizontal
// sight line runs through the dense air and the land closes in at ~1.5 km;
// a peak's summit stands out of it; and from a hill above the layer the
// lowland a few km off is hidden -- the line down to it crosses kilometres
// of the dense air -- while the ground just below, seen steeply, is not.
// Terrain-following mist (fog.hlsl's map) cannot do that: it thins over a
// hilltop as much as over a valley floor, and climbing cleared the view.
//
//   ground  shallow and dense: the lowland's ~1.5 km
//   valley  shallower and denser still, swelling after dawn and blown away
//           by wind: the morning's sea of fog
//   deep    thin and tall: peaks fade by ~20 km
//
// Analytic: the optical depth of an exponential layer along a straight ray
// has a closed form, exact at any range -- the sky included -- and cheap per
// pixel; the froxel mist keeps the near field's patches and light shafts.
//
//   hfog_a  ground sigma at the base (1/m), its scale height (m); valley the same
//   hfog_b  deep sigma, its scale height; the base's altitude; w > 0.5 on, and
//           the metres lit by the horizon's mean before the sun's angle
//   hfog_c  the fog's colour: x how far towards grey (cloud cover), y its
//           dimming (a storm deck), z the albedo, w the eye's sky share
//
// An includer that defines HAZE_TERRAIN_SHADOW also declares g_haze_shadow
// (Texture3D<float2>, atmosphere.hlsl's cs_aerial: the fog's light that lies
// in the terrain's shadow) and the constant haze_shade (x the SKY's share of
// what lights the air; w on), and the haze's glow then takes the terrain's
// shadow (height_fog_shadowed).

#include "engine/render/shaders/hfog_tau.hlsli"

// What thick fog looks like along this direction: the sky's own horizon --
// warm and bright towards the sun (the atmosphere's Mie glow is in the
// table), cool away from it, dark at night -- so the land fades into the
// horizon rather than into a grey wall; greyed and dimmed as the deck
// closes, as fill_light greys the sky light.
//
// The horizon is read at the azimuth whose angle to the sun is the RAY's
// angle to the sun, not at the ray's own azimuth. What the air sends along
// a ray depends on the scattering angle; the azimuth alone handed every
// ray towards the sun's azimuth -- 30 degrees down at the grass included --
// the glow two degrees from a low sun: a glaring orange column standing in
// the fog at dawn and dusk. A level ray keeps its own azimuth exactly (the
// land still fades into the horizon behind it); a ray down or up takes the
// horizon as far round from the sun as its true angle says.
// The albedo, then greyed and dimmed under the deck.
float3 hfog_tint(float3 c) {
    c *= hfog_c.z;
    const float y = dot(c, float3(0.2126f, 0.7152f, 0.0722f));
    return lerp(c, float3(y, y, y), hfog_c.x) * hfog_c.y;
}

float3 hfog_colour(float3 d) {
    // The horizon row read, e = 0.04 radians up.
    const float ce = 0.99920011f, se = 0.03998933f;     // cos e, sin e
    float2 sh = sky_sun_dir.xz;
    const float ch = length(sh);                        // cos of the sun's elevation
    sh = ch > 1e-4f ? sh / ch : float2(1.0f, 0.0f);
    // cos(theta) = ce ch cos(phi) + se sun.y, solved for phi, the azimuth
    // from the sun's: clamped where no level direction is that close to the
    // sun (a ray up at a high sun) or that far.
    const float cphi = clamp((dot(d, sky_sun_dir) - se * sky_sun_dir.y) / max(ce * ch, 1e-4f), -1.0f, 1.0f);
    const float sphi = sqrt(max(1.0f - cphi * cphi, 0.0f));
    // To the side of the sun the ray is on.
    const float side = (sh.x * d.z - sh.y * d.x) < 0.0f ? -1.0f : 1.0f;
    const float2 az = cphi * sh + (side * sphi) * float2(-sh.y, sh.x);
    return hfog_tint(sky_view_at(float3(az.x * ce, se, az.y * ce)));
}

// The horizon's mean round the compass, away from the sun's own azimuth
// (30, 90 and 150 degrees from it; the table is symmetric about it): the
// fog's light with the sun's glow spread out of it.
float3 hfog_mean() {
    const float ce = 0.99920011f, se = 0.03998933f;
    float2 sh = sky_sun_dir.xz;
    const float ch = length(sh);
    sh = ch > 1e-4f ? sh / ch : float2(1.0f, 0.0f);
    const float2 sp = float2(-sh.y, sh.x);
    const float2 a30 = 0.8660254f * sh + 0.5f * sp, a90 = sp, a150 = -0.8660254f * sh + 0.5f * sp;
    const float3 c = (sky_view_at(float3(a30.x * ce, se, a30.y * ce)) + sky_view_at(float3(a90.x * ce, se, a90.y * ce)) +
                      sky_view_at(float3(a150.x * ce, se, a150.y * ce))) * (1.0f / 3.0f);
    return hfog_tint(c);
}

// (in-scattered light, transmittance) from the eye `o` along `d` for `t`
// metres. Near the eye the air is lit as the eye is (hfog_c.w, the GI's
// share of open sky), so a sealed chamber does not glow with daylit fog.
//
// The first hfog_b.w metres take the horizon's mean round the compass, not
// the sun's angle: the fog has no shadows, and towards a low sun the air
// round the eye -- the shade of a wood, the lee of a hill -- glowed with
// the sun's whole aureole (the meter's mean 39 -> 216 nits at dusk in the
// spawn wood). The froxel mist draws that stretch's sunlit air, through the
// cascades. Past it the air is lit by angle, so distant land still fades
// into the horizon behind it.
#ifdef HAZE_TERRAIN_SHADOW
// The terrain's shadow on the fog's light (haze_shadow.hlsli). The fog's
// light is the sky's horizon at the ray's scattering angle -- mostly the SUN,
// scattered, towards a low one -- and air in a ridge's shadow is lit by the
// sky alone, haze_shade.x of it (worked out on the CPU from the sky's and
// the key light's illuminance). What is taken out is the in-scatter weight
// that lies in shadow, which the aerial pass accumulates along its slices
// (atmosphere.hlsl's cs_aerial, g_haze_shadow): (near, far), split where the
// fog's colour changes from the horizon's mean to the ray's own at hfog_b.w.
// Read as the aerial volume is (aerial(), above), so it costs a pixel one
// 3D fetch where a per-pixel march of 16 taps cost 0.6 ms at 1440p.
float2 haze_shadow_sums(float2 uv, float dist) {
    const float w = sqrt(saturate(dist / far_plane)) * 32.0f - 1.0f;
    float2 s = g_haze_shadow.SampleLevel(g_linear, float3(uv, (max(w, 0.0f) + 0.5f) / 32.0f), 0);
    if (w < 0.0f) s *= w + 1.0f;
    return s;
}
#endif

// uv.x < 0: no terrain shadow (a reflection, or an includer without it).
float4 height_fog_shadowed(float3 o, float3 d, float t, float lit, float2 uv) {
    const float tau = hfog_tau(o, d, t);
    if (tau <= 1e-5f) return float4(0.0f, 0.0f, 0.0f, 1.0f);
    const float T = exp(-min(tau, 60.0f));
    const float near_t = min(t, hfog_b.w);
    const float Tn = exp(-min(hfog_tau(o, d, near_t), 60.0f));
    const float3 M = hfog_mean(), C = hfog_colour(d);
    float3 L = M * (1.0f - Tn) + C * (Tn - T);
#ifdef HAZE_TERRAIN_SHADOW
    if (uv.x >= 0.0f && haze_shade.w > 0.5f) {
        const float2 sh = haze_shadow_sums(uv, t);
        const float3 A = M * haze_shade.x;
        L = max(L - sh.x * max(M - A, 0.0f) - sh.y * max(C - A, 0.0f), 0.0f);
    }
#endif
    return float4(L * lit, T);
}

float4 height_fog_lit(float3 o, float3 d, float t, float lit) {
    return height_fog_shadowed(o, d, t, lit, float2(-1.0f, -1.0f));
}

float4 height_fog(float3 o, float3 d, float t) {
    return height_fog_lit(o, d, t, lerp(hfog_c.w, 1.0f, saturate((t - 64.0f) / 192.0f)));
}

#endif
