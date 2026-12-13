// Splats (docs/adr-018 decision 7): a deferred decal. Each splat's box is
// drawn by its back faces; a pixel reads the scene's depth, and a point of
// the scene inside the box takes the splat's pattern as a MULTIPLY on the
// direct and ambient targets (an albedo change, for a diffuse surface) and
// takes the puddle's reflection away under it. See engine/render/splats.h.

cbuffer SplatConstants : register(b0) {
    row_major float4x4 vp;     // jittered, the camera at the origin
    row_major float4x4 inv;    // ... its inverse
    float2 inv_size;
    float2 pad0;
};

struct Splat {
    float3 centre; float half;     // camera-relative
    float3 t;      float thick;
    float3 n;      float alpha;
    float3 b;      float seed;
    float3 colour; float pad;
};
StructuredBuffer<Splat> g_splats : register(t0);
Texture2D<float> g_depth : register(t1);

struct VSOut {
    float4 clip : SV_Position;
    nointerpolation uint id : TEXCOORD0;
};

static const uint kCube[36] = {0, 2, 1, 1, 2, 3,  4, 5, 6, 5, 7, 6,  0, 1, 4, 1, 5, 4,
                               2, 6, 3, 3, 6, 7,  0, 4, 2, 2, 4, 6,  1, 3, 5, 3, 7, 5};

VSOut vs_splat(uint v : SV_VertexID, uint inst : SV_InstanceID) {
    const Splat s = g_splats[inst];
    const uint c = kCube[v];
    const float3 o = float3((c & 1u) ? 1.0f : -1.0f, (c & 2u) ? 1.0f : -1.0f, (c & 4u) ? 1.0f : -1.0f);
    const float3 p = s.centre + s.t * (o.x * s.half) + s.n * (o.y * s.thick) + s.b * (o.z * s.half);
    VSOut r;
    r.clip = mul(float4(p, 1.0f), vp);
    r.id = inst;
    return r;
}

float hash12(float2 p) {
    float3 q = frac(float3(p.xyx) * 0.1031f);
    q += dot(q, q.yzx + 33.33f);
    return frac((q.x + q.y) * q.z);
}

float vnoise(float2 p) {
    const float2 i = floor(p), f = frac(p);
    const float2 u = f * f * (3.0f - 2.0f * f);
    const float a = hash12(i), b = hash12(i + float2(1, 0)), c = hash12(i + float2(0, 1)), d = hash12(i + float2(1, 1));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

// How much of a point of the splat's plane is blood: a ragged pool, darker
// where it is deep, and droplets flung round it. `q` in [-1, 1]^2.
float splat_cover(float2 q, float seed) {
    const float2 sq = float2(seed * 0.137f, seed * 0.311f);
    const float r = length(q);
    const float edge = 0.3f + 0.26f * vnoise(q * 2.3f + sq) + 0.12f * vnoise(q * 6.1f + sq * 1.7f);
    float cov = smoothstep(edge + 0.04f, edge - 0.04f, r);
    // Droplets: a jittered grid, a few cells kept, more of them further out.
    const float2 g = q * 4.5f + sq;
    const float2 cell = floor(g);
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            const float2 c = cell + float2(x, y);
            const float h = hash12(c + 17.0f);
            const float2 ctr = c + float2(hash12(c + 3.1f), hash12(c + 7.7f));
            const float2 cq = (ctr - sq) / 4.5f;
            const float keep = smoothstep(0.35f, 0.75f, length(cq)) * (1.0f - smoothstep(0.85f, 1.0f, length(cq)));
            const float rad = 0.08f + 0.22f * hash12(c + 11.3f);
            const float d = length(g - ctr);
            if (h < 0.45f * keep) cov = max(cov, smoothstep(rad, rad * 0.6f, d));
        }
    }
    return cov * (0.8f + 0.2f * vnoise(q * 5.0f + sq * 2.3f));
}

struct PSOut {
    float4 direct : SV_Target0;
    float4 ambient : SV_Target1;
    float4 puddle : SV_Target2;
};

PSOut ps_splat(VSOut i) {
    const Splat s = g_splats[i.id];
    const float z = g_depth.Load(int3(int2(i.clip.xy), 0));
    const float2 uv = i.clip.xy * inv_size;
    const float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    const float4 h = mul(float4(ndc, z, 1.0f), inv);
    const float3 P = h.xyz / h.w;
    // The surface's own normal from the depth, before any discard: a splat
    // laid on the ground must not smear down the side of a trunk beside it.
    float3 ns = cross(ddx(P), ddy(P));
    const float nl = length(ns);
    ns = nl > 1e-12f ? ns / nl : s.n;
    if (dot(ns, -P) < 0.0f) ns = -ns;
    const float3 d = P - s.centre;
    const float3 l = float3(dot(d, s.t) / s.half, dot(d, s.n) / s.thick, dot(d, s.b) / s.half);
    if (z >= 1.0f || any(abs(l) > 1.0f)) discard;
    float a = splat_cover(l.xz, s.seed);
    a *= 1.0f - smoothstep(0.5f, 1.0f, abs(l.y));
    a *= saturate(dot(ns, s.n) * 2.5f - 0.75f);
    a *= s.alpha;
    if (a < 0.003f) discard;
    // What blood does to an albedo: a dark red, darker still where deep.
    const float3 tint = saturate(s.colour * 2.6f);
    PSOut o;
    o.direct = float4(lerp(float3(1, 1, 1), tint, a), 1.0f);
    o.ambient = o.direct;
    o.puddle = (1.0f - a).xxxx;
    return o;
}
