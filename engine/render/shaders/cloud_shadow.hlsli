// ---------------------------------------------------------------------------
// The clouds' shadow at a world point (ADR-005 C2; clouds.hlsl cs_shadow).
//
// `map` is the top-down transmittance of the key light through the cloud
// layer, indexed in the plane of the cloud BASE; `cs` its centre x, z, half
// extent (m) and the base's altitude (m); `l` towards the key light. A point
// slides along the light onto the base's plane to find its texel, so one map
// serves every height. Outside the map, its edge.
//
// One function for every reader -- the composite's direct light, the sea's
// glint and body, the mist's in-scatter -- so they all see the same clouds.
//
// The map is soft and its grid rides with the clouds (clouds.hlsl), so a
// bilinear read of it fades from frame to frame and never steps.
// ---------------------------------------------------------------------------
#ifndef CLOUD_SHADOW_HLSLI
#define CLOUD_SHADOW_HLSLI

// The lowest the light is taken to stand, as the sine of its elevation (3.4
// degrees): under it the slide along the light runs away, and a map that gave
// up there put a setting sun back at full strength under a closed sky.
// Clouds::kMinLightY is the same number.
static const float kCloudMinY = 0.06f;

float cloud_shadow_at(Texture2D<float> map, SamplerState s, float4 cs, float3 l, float3 p) {
    if (cs.z <= 0.0f) return 1.0f;
    const float2 q = p.xz + l.xz * ((cs.w - p.y) / max(l.y, kCloudMinY));
    // Past the map's edge, its nearest edge texel -- not 1. Distant mist and
    // haze slide out of the 12 km map, and taking full sun there drew a lit
    // band of mist down the side of the frame under a closed storm deck.
    const float2 uv = clamp((q - cs.xy) / (2.0f * cs.z) + 0.5f, 0.001f, 0.999f);
    return map.SampleLevel(s, uv, 0);
}

#endif
