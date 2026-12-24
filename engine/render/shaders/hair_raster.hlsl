// ---------------------------------------------------------------------------
// Strand hair: segments into the layered visibility buffer (docs/adr-029
// decision 1; after Kulikov 2025, whose layout and 32-bit payload it is).
//
// A pixel has HAIR_LAYERS words of (10 bits of depth over the groom's own range,
// 22 bits of segment), nearest first, kept in order by a chain of InterlockedMin,
// and a word that sums coverage. A thread rasterises one segment, stepping along
// its major axis; coverage is the strand's own width through a box a pixel wide,
// so a strand a twentieth of a pixel across is drawn at a twentieth, steadily.
// ---------------------------------------------------------------------------
#include "engine/render/shaders/hair_common.hlsli"
#include "engine/render/shaders/hair_cover.hlsli"

RWStructuredBuffer<float4> u_pos    : register(u1, space1);
RWStructuredBuffer<uint>   u_vis    : register(u4, space1);
RWStructuredBuffer<uint>   u_seen   : register(u6, space1);    // a point's last frame on screen
Texture2D<float>           t_depth  : register(t61);

[numthreads(64, 1, 1)]
void cs_vis_clear(uint3 grp : SV_GroupID, uint gi : SV_GroupIndex) {
    const uint x = (grp.y * 16384u + grp.x) * 64u + gi;
    const uint pixels = uint(h_rect.z) * uint(h_rect.w);
    if (x >= pixels) return;
    const uint b = h_n2.y + x * HAIR_WORDS;
    [unroll] for (uint k = 0u; k < HAIR_LAYERS; ++k) u_vis[b + k] = 0xFFFFFFFFu;
    u_vis[b + HAIR_LAYERS] = 0u;
}

[numthreads(64, 1, 1)]
void cs_raster(uint3 grp : SV_GroupID, uint gi : SV_GroupIndex) {
    const uint x = (grp.y * 16384u + grp.x) * 64u + gi;
    const uint P = h_n.y, st = h_n.w, segs = (P - 1u) / st;
    const uint s = x / segs, i = (x - s * segs) * st;
    if (s >= h_n.x) return;
    const uint pa = s * P + i, pb = pa + st;
    HairSeg q;
    if (!hair_seg(u_pos[pa], u_pos[pb], q)) return;
    // The segment's name is its first point: strand x points + i, 22 bits.
    const float3 lo = float3(min(q.a.xy, q.b.xy) - q.reach, 0.0f), hi = float3(max(q.a.xy, q.b.xy) + q.reach, 0.0f);
    const int2 p0 = max(int2(floor(lo.xy)), 0), p1 = min(int2(floor(hi.xy)), h_rect.zw - 1);
    if (p0.x > p1.x || p0.y > p1.y) return;
    const bool steep = q.steep;
    int m = steep ? p0.y : p0.x;
    const int m1 = steep ? p1.y : p1.x;
    const int nlo = steep ? p0.x : p0.y, nhi = steep ? p1.x : p1.y;
    // One flat loop over both axes, so a wave's lanes are never held by the
    // widest strand in it.
    int n, n1;
    float along;
    hair_span(q, m, n, n1, along);
    n = max(n, nlo);
    n1 = min(n1, nhi);
    bool any_ = false;
    [loop] for (uint guard = 0u; guard < 4096u; ++guard) {
        if (n > n1) {
            if (++m > m1) break;
            hair_span(q, m, n, n1, along);
            n = max(n, nlo);
            n1 = min(n1, nhi);
            continue;
        }
        const int2 px = steep ? int2(n, m) : int2(m, n);
        ++n;
        float t;
        const float cov = hair_cover(q, px, t);
        if (cov <= 0.0002f) continue;
        const float w = hair_depth(q, t);
        const int2 sp = int2((float2(px + h_rect.xy) + 0.5f) * h_screen.z);
        if (hair_ndc_z(w) > t_depth[sp]) continue;
        const uint b = h_n2.y + (uint(px.y) * uint(h_rect.z) + uint(px.x)) * HAIR_WORDS;
        InterlockedAdd(u_vis[b + HAIR_LAYERS], uint(cov * 4096.0f + 0.5f));
        any_ = true;
        uint v = (uint(saturate((w - h_depth.x) * h_depth.y) * 1022.0f) << 22) | pa;
        // Behind everything kept already: most fragments, in a full head.
        if (u_vis[b + HAIR_LAYERS - 1u] <= v) continue;
        [unroll] for (uint k = 0u; k < HAIR_LAYERS; ++k) {
            uint old;
            InterlockedMin(u_vis[b + k], v, old);
            v = max(old, v);
        }
    }
    if (any_) {
        u_seen[pa] = h_n2.w;
        u_seen[pb] = h_n2.w;
    }
}
