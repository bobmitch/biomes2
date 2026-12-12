// ---------------------------------------------------------------------------
// The terrain's shadow on the AIR: how much of the key light reaches a point
// in the air, from far_shadow.hlsl's shadow top over each column (the height
// below which the air there is in the terrain's shadow, and the penumbra
// width at the ridge that casts it). 1 over it, 0 under it, 1 outside the far
// map and faded over its last tenth, as the surfaces' far shadow is. Read by
// the height fog (haze.hlsli) and the atmosphere's aerial volume
// (atmosphere.hlsl): a sunset under a cliff that hides the sun glowed as if
// the air in its shadow were lit.
//   far   the far map's corner x, z, its extent; w > 0.5 on
// ---------------------------------------------------------------------------
#ifndef HAZE_SHADOW_HLSLI
#define HAZE_SHADOW_HLSLI

float haze_air_lit_at(Texture2D<float2> top, SamplerState lin, float4 far, float3 p) {
    if (far.w < 0.5f) return 1.0f;
    const float2 uv = float2((p.x - far.x) / far.z, 1.0f - (p.z - far.y) / far.z);
    const float2 e = min(uv, 1.0f - uv);
    if (min(e.x, e.y) <= 0.0f) return 1.0f;
    const float2 sw = top.SampleLevel(lin, uv, 0);
    const float v = saturate((p.y - sw.x) / max(sw.y, 1.0f) + 0.5f);
    return lerp(1.0f, v, saturate(min(e.x, e.y) * 10.0f));
}

#endif
