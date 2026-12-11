// The map (ADR-016, engine/map/map_renderer.cpp): the painted image and the
// player's arrow, into a rect on the back buffer, before RmlUi's overlay.
//
// The map follows the 3D VIEW: screen right is world +x, screen up is world
// -z (map_view.h says why). Since 2026-12-10 the sky agrees: +x is east. The arithmetic is map_view.h's, written once more here; --map-test
// reads the still back and checks this copy against that one.
//
// The target is the back buffer after the tonemap, display-encoded, and the
// image is display-encoded sRGB, so it is written as it is read.

cbuffer MapConstants : register(b0) {
    float4 m_rect;       // x, y, w, h in pixels
    float4 m_view;       // centre x, centre z, metres per pixel, image extent
    float4 m_player;     // x, z, facing x, facing z (world)
    float4 m_misc;       // 1/target w, 1/target h, disc radius, 1 if the mask is bound
    float4 m_fog;        // unexplored ground, display-encoded rgb; w the arrow's size in px
};

Texture2D<float4> g_map : register(t0);
// Where the player has been (engine/map/explored.h), 0..1, filtered so the
// edge of the known is soft. Everything unseen -- the SEA included, or the
// fog's edge would draw every coastline -- is one flat colour.
Texture2D<float> g_mask : register(t1);
SamplerState g_smp : register(s0);

struct MapOut {
    float4 pos : SV_Position;
    float2 px : TEXCOORD0;   // target pixels
};

MapOut vs_map(uint id : SV_VertexID) {
    const float2 corner[6] = {float2(0, 0), float2(1, 0), float2(0, 1), float2(0, 1), float2(1, 0), float2(1, 1)};
    const float2 c = corner[id];
    MapOut o;
    o.px = m_rect.xy + c * m_rect.zw;
    o.pos = float4(o.px.x * 2.0 * m_misc.x - 1.0, 1.0 - o.px.y * 2.0 * m_misc.y, 0.0, 1.0);
    return o;
}

// Signed distance to a triangle (Inigo Quilez), in pixels.
float tri_sd(float2 p, float2 a, float2 b, float2 c) {
    const float2 e0 = b - a, e1 = c - b, e2 = a - c;
    const float2 v0 = p - a, v1 = p - b, v2 = p - c;
    const float2 pq0 = v0 - e0 * saturate(dot(v0, e0) / dot(e0, e0));
    const float2 pq1 = v1 - e1 * saturate(dot(v1, e1) / dot(e1, e1));
    const float2 pq2 = v2 - e2 * saturate(dot(v2, e2) / dot(e2, e2));
    const float s = sign(e0.x * e2.y - e0.y * e2.x);
    const float2 d = min(min(float2(dot(pq0, pq0), s * (v0.x * e0.y - v0.y * e0.x)),
                             float2(dot(pq1, pq1), s * (v1.x * e1.y - v1.y * e1.x))),
                         float2(dot(pq2, pq2), s * (v2.x * e2.y - v2.y * e2.x)));
    return -sqrt(d.x) * sign(d.y);
}

// The player's arrow alone, ALPHA-BLENDED and drawn AFTER RmlUi (map_renderer
// .cpp's draw_arrows): a mark is an RmlUi element over the map, and drawn in
// the map's own pass the arrow went UNDER the death mark you respawn beside.
// Returns how much of the pixel it covers and its colour.
float4 arrow_at(float2 px) {
    const float2 mid = m_rect.xy + 0.5 * m_rect.zw;
    const float2 pp = mid + float2(m_player.x - m_view.x, m_player.y - m_view.y) / m_view.z;
    float2 f = float2(m_player.z, m_player.w);
    f = length(f) > 1e-4 ? normalize(f) : float2(0.0, -1.0);
    const float2 side = float2(-f.y, f.x);
    const float s = abs(m_fog.w) > 0.0 ? abs(m_fog.w) : 11.0;
    const float2 tip = pp + f * s;
    const float2 bl = pp - f * (0.65 * s) + side * (0.6 * s);
    const float2 br = pp - f * (0.65 * s) - side * (0.6 * s);
    const float d = tri_sd(px, tip, bl, br);
    const float outline = 1.0 - saturate(d - 2.0);
    const float fill = 1.0 - saturate(d + 0.5);
    float3 col = lerp(float3(0.05, 0.05, 0.06), float3(1.0, 0.86, 0.35), fill / max(outline, 1e-4));
    return float4(col, outline);
}

float4 ps_arrow(MapOut i) : SV_Target {
    const float4 a = arrow_at(i.px);
    if (a.a <= 0.0) discard;
    return a;
}

float4 ps_map(MapOut i) : SV_Target {
    const float2 mid = m_rect.xy + 0.5 * m_rect.zw;
    // screen_to_world
    const float wx = m_view.x + (i.px.x - mid.x) * m_view.z;
    const float wz = m_view.y + (i.px.y - mid.y) * m_view.z;
    const float ext = m_view.w;
    const float2 uv = float2(wx, wz) / ext + 0.5;
    // Past the image the sampler CLAMPS to its edge, which is open sea
    // outside the disc: a constant here drew a seam where the two differed.
    float3 col = g_map.Sample(g_smp, uv).rgb;
    if (m_misc.w > 0.5) col = lerp(m_fog.rgb, col, g_mask.Sample(g_smp, uv));

    // The player's arrow is NOT drawn here but over the UI (ps_arrow).
    return float4(col, 1.0);
}
