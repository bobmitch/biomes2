// ---------------------------------------------------------------------------
// Strand hair as a caster (docs/adr-029 decision 6).
//
// On the TERRAIN's root signature, inside the pass that draws the bodies: a
// quad a segment, a few thousand strands widened to stand for them all and never
// thinner than the map can hold. Its constants are the pass's MeshConstants, the
// matrix already carrying the groom's origin and the words after it its own.
// ---------------------------------------------------------------------------
cbuffer MeshConstants : register(b0) {
    row_major float4x4 view_proj;        // from the groom's origin
    float  c_width;   float c_points;    // a strand's width (m), points a strand
    float  c_min_px;  float c_clear;     // the least half width in clip units; nothing within this of...
    float3 c_light;   float c_pad;       // ... the light (a carried torch), from the origin
};
StructuredBuffer<float4> c_pos : register(t0);

struct CastOut { float4 clip : SV_Position; float3 at : TEXCOORD0; };
CastOut vs_hair_cast(uint vid : SV_VertexID, uint s : SV_InstanceID) {
    static const uint2 kQuad[6] = {uint2(0, 0), uint2(1, 0), uint2(0, 1), uint2(0, 1), uint2(1, 0), uint2(1, 1)};
    const uint P = uint(c_points + 0.5f), i = vid / 6u;
    const uint2 q = kQuad[vid - i * 6u];
    const uint b = s * P + i;
    const float4 a4 = c_pos[b], b4 = c_pos[b + 1u];
    const float3 wa = a4.xyz, wb = b4.xyz;
    const float4 ca = mul(float4(wa, 1.0f), view_proj), cb = mul(float4(wb, 1.0f), view_proj);
    CastOut o;
    const float4 c = q.x ? cb : ca;
    o.at = q.x ? wb : wa;
    float2 d = cb.xy / max(abs(cb.w), 1e-4f) - ca.xy / max(abs(ca.w), 1e-4f);
    const float l = length(d);
    d = l > 1e-7f ? d / l : float2(1.0f, 0.0f);
    // The matrix's own scale: clip units a metre across the view.
    const float k = length(float3(view_proj[0][0], view_proj[1][0], view_proj[2][0]));
    // No width at both ends is hair under a hat, which casts nothing.
    const float h = a4.w + b4.w <= 0.0f ? 0.0f : max(0.5f * c_width * (q.x ? b4.w : a4.w) * k, c_min_px * c.w);
    o.clip = c + float4(float2(-d.y, d.x) * ((q.y ? 1.0f : -1.0f) * h), 0.0f, 0.0f);
    return o;
}
void ps_hair_cast(CastOut i) {
    const float3 d = i.at - c_light;
    if (dot(d, d) < c_clear * c_clear) discard;
}
