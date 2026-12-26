// ---------------------------------------------------------------------------
// Strand hair: the guides' motion, the strands that follow them, and the
// density volume (docs/adr-029 decisions 2 to 4).
//
//   cs_body_*     the body as it stands this frame, as a distance field
//   cs_vgrid_clear / cs_vgrid_splat   the guides' velocities on a 24^3 grid, for
//                                     the friction between neighbours
//   cs_sim        a thread a guide: integrate, sweep the constraints root to tip,
//                 `substeps` times; then each point's place and frame
//   cs_strands    a thread a point of a drawn strand, from its three guides
//   cs_dens_*     strands into the 64^3 volume: hairs crossed per metre
// ---------------------------------------------------------------------------
#include "engine/render/shaders/hair_common.hlsli"

StructuredBuffer<uint2>  s_rest      : register(t0, space1);   // strands x points
StructuredBuffer<uint4>  s_info      : register(t1, space1);
StructuredBuffer<float4> s_grest     : register(t2, space1);   // guides x points
StructuredBuffer<uint2>  s_ginfo     : register(t3, space1);
StructuredBuffer<Bone>   s_bones     : register(t4, space1);   // 16 now, 16 last frame
StructuredBuffer<float>  s_sdf       : register(t5, space1);
struct BodyPoint { float3 p; uint n; uint joints, weights; };   // hair::BodySurface::Point
StructuredBuffer<BodyPoint> s_skin   : register(t6, space1);
StructuredBuffer<Bone>   s_all       : register(t7, space1);   // every joint of the body, now
Texture3D<float>         t_density   : register(t62);
Texture3D<float4>        t_body      : register(t63);          // the way out of the body; w metres from it, < 0 in it
cbuffer BodyPass : register(b3, space1) { uint4 b_pass; };     // from, to (cells into u_near), step; points
SamplerState             s_lin       : register(s3);

RWStructuredBuffer<float4> u_guide  : register(u0, space1);    // guides x points x 3: place, velocity, frame
RWStructuredBuffer<float4> u_pos    : register(u1, space1);    // this frame's strands; w a point's width, 0..1
RWStructuredBuffer<int>    u_grid   : register(u3, space1);    // density, fixed point
RWStructuredBuffer<int>    u_vgrid  : register(u7, space1);    // 24^3 x 4: velocity x weight, weight
RWTexture3D<float>         u_density : register(u8, space1);

RWTexture3D<float4>        u_body   : register(u9, space1);
RWStructuredBuffer<uint>   u_near   : register(u10, space1);   // 2 x 64^3: which point is nearest, metres above it
struct PosedPoint { float4 p; float4 n; };
RWStructuredBuffer<PosedPoint> u_posed : register(u11, space1);

static const float kDens = 256.0f;
static const float kVel = 1024.0f;
static const float kSolid = 600.0f;      // what the skull is worth, hairs a metre

Bone skin_of(uint2 info, float a) {
    Bone o;
    o.r0 = o.r1 = o.r2 = 0.0f;
    [unroll] for (uint k = 0u; k < 4u; ++k) {
        const float w = float((info.y >> (8u * k)) & 255u) * (1.0f / 255.0f);
        const uint j = (info.x >> (8u * k)) & 15u;
        const Bone n = s_bones[j], p = s_bones[16u + j];
        o.r0 += w * lerp(p.r0, n.r0, a);
        o.r1 += w * lerp(p.r1, n.r1, a);
        o.r2 += w * lerp(p.r2, n.r2, a);
    }
    return o;
}

float4 bone_quat(Bone b) {
    // The rotation of a uniformly scaled matrix.
    const float s = rsqrt(max(dot(b.r0.xyz, b.r0.xyz), 1e-12f));
    const float3 x = b.r0.xyz * s, y = b.r1.xyz * s, z = b.r2.xyz * s;   // rows
    const float t = x.x + y.y + z.z;
    float4 q;
    if (t > 0.0f) q = float4(z.y - y.z, x.z - z.x, y.x - x.y, 1.0f + t);
    else if (x.x > y.y && x.x > z.z) q = float4(1.0f + x.x - y.y - z.z, x.y + y.x, x.z + z.x, z.y - y.z);
    else if (y.y > z.z) q = float4(x.y + y.x, 1.0f + y.y - x.x - z.z, y.z + z.y, x.z - z.x);
    else q = float4(x.z + z.x, y.z + z.y, 1.0f + z.z - x.x - y.y, y.x - x.y);
    return normalize(q);
}

float3 to_bind(float3 p) {
    const float4 h = float4(p, 1.0f);
    return float3(dot(h_inv0, h), dot(h_inv1, h), dot(h_inv2, h));
}

// The baked field, metres in the WORLD's scale, and which way is out.
float sdf_at(float3 p, out float3 n) {
    const float3 x = (to_bind(p) - h_sdf.xyz) / h_sdf.w;
    const float top = float(h_sdf_n.x) - 1.001f;
    n = float3(0.0f, 1.0f, 0.0f);
    if (any(x < 0.0f) || any(x > top)) return 1.0f;
    const uint3 i = uint3(x);
    const float3 f = x - float3(i);
    const uint N = h_sdf_n.x, b = (i.z * N + i.y) * N + i.x;
    const float a00 = s_sdf[b], a10 = s_sdf[b + 1u], a01 = s_sdf[b + N], a11 = s_sdf[b + N + 1u];
    const uint c = b + N * N;
    const float b00 = s_sdf[c], b10 = s_sdf[c + 1u], b01 = s_sdf[c + N], b11 = s_sdf[c + N + 1u];
    const float lo = lerp(lerp(a00, a10, f.x), lerp(a01, a11, f.x), f.y);
    const float hi = lerp(lerp(b00, b10, f.x), lerp(b01, b11, f.x), f.y);
    const float3 g = float3(lerp(lerp(a10 - a00, a11 - a01, f.y), lerp(b10 - b00, b11 - b01, f.y), f.z),
                            lerp(lerp(a01 - a00, a11 - a10, f.x), lerp(b01 - b00, b11 - b10, f.x), f.z), hi - lo);
    // Back to the world's axes: the inverse's transpose, which is the head's
    // own rotation.
    const float3 w = h_inv0.xyz * g.x + h_inv1.xyz * g.y + h_inv2.xyz * g.z;
    n = w * rsqrt(max(dot(w, w), 1e-12f));
    return lerp(lo, hi, f.z) * h_phys.w;
}

float3 dens_uvw(float3 p, out bool inside) {
    const float3 x = (p - h_grid.xyz) / (h_grid.w * float(HAIR_GRID));
    inside = all(x > 0.0f) && all(x < 1.0f);
    const float m = 0.5f / float(HAIR_GRID);
    const float3 c = clamp(x, m, 1.0f - m);
    return float3(c.xy, (c.z + float(h_n2.z)) * (1.0f / 8.0f));   // HairSystem::kMaxBodies slices
}
// The body under the head, and what is worn on it: how far, and which way is out.
float4 body_at(float3 p) {
    bool in_;
    const float3 uvw = dens_uvw(p, in_);
    return in_ ? t_body.SampleLevel(s_lin, uvw, 0.0f) : float4(0.0f, 1.0f, 0.0f, 1.0f);
}

// Out of the head and out of the body; 1 if it touched.
float collide(inout float3 p, float skin) {
    float hit = 0.0f;
    const float4 b = body_at(p);
    if (b.w < skin) { p += b.xyz * ((skin - b.w) * rsqrt(max(dot(b.xyz, b.xyz), 1e-6f))); hit = 1.0f; }
    float3 n;
    const float d = sdf_at(p, n);
    if (d < skin) { p += n * (skin - d); hit = 1.0f; }
    return hit;
}

float density_at(float3 p) {
    bool in_;
    const float3 uvw = dens_uvw(p, in_);
    return in_ ? t_density.SampleLevel(s_lin, uvw, 0.0f) : 0.0f;
}

float vn(float3 p) {
    const float3 i = floor(p), f = p - i, u = f * f * (3.0f - 2.0f * f);
    const uint3 c = uint3(int3(i) + 4096);
    float r[8];
    [unroll] for (uint k = 0u; k < 8u; ++k) {
        const uint3 q = c + uint3(k & 1u, (k >> 1u) & 1u, k >> 2u);
        r[k] = hair_rand(q.x * 73856093u ^ q.y * 19349663u ^ q.z * 83492791u);
    }
    return lerp(lerp(lerp(r[0], r[1], u.x), lerp(r[2], r[3], u.x), u.y),
                lerp(lerp(r[4], r[5], u.x), lerp(r[6], r[7], u.x), u.y), u.z) * 2.0f - 1.0f;
}

// ---- the body it lies on --------------------------------------------------------
//
// Points of the body's own skin (and of whatever is worn), posed as it is drawn:
// each cell round the head learns which is NEAREST -- the cells beside a point from
// the point, the rest by jump flooding -- and so how far the skin is and which side
// of it the cell is on. Cells of a centimetre and a half hold a shoulder to a
// millimetre, since what is kept is the distance to a plane; a finger they do not.

[numthreads(64, 1, 1)]
void cs_body_clear(uint3 id : SV_DispatchThreadID) { u_near[id.x] = 0xFFFFFFFFu; }

uint near_key(float3 cell, PosedPoint q, uint i) {
    const float l = length(cell - q.p.xyz) / h_grid.w;
    return (min(uint(l * 512.0f), 65534u) << 16) | i;
}
float3 cell_at(int3 c) { return h_grid.xyz + (float3(c) + 0.5f) * h_grid.w; }

[numthreads(64, 1, 1)]
void cs_body_splat(uint3 id : SV_DispatchThreadID) {
    if (id.x >= b_pass.w) return;
    const BodyPoint s = s_skin[id.x];
    const float3 n = float3(s.n & 1023u, (s.n >> 10) & 1023u, (s.n >> 20) & 1023u) * (2.0f / 1023.0f) - 1.0f;
    PosedPoint q;
    q.p = q.n = 0.0f;
    [unroll] for (uint k = 0u; k < 4u; ++k) {
        const float w = float((s.weights >> (8u * k)) & 255u) * (1.0f / 255.0f);
        const Bone b = s_all[(s.joints >> (8u * k)) & 255u];
        q.p.xyz += w * bone_point(b, s.p);
        q.n.xyz += w * float3(dot(b.r0.xyz, n), dot(b.r1.xyz, n), dot(b.r2.xyz, n));
    }
    q.n.xyz = normalize(q.n.xyz + 1e-7f);
    q.n.w = float((s.n >> 30) & 1u);
    u_posed[id.x] = q;
    const int3 c = int3(floor((q.p.xyz - h_grid.xyz) / h_grid.w - 0.5f));
    if (any(c < -2) || any(c > HAIR_GRID)) return;
    [loop] for (uint j = 0u; j < 64u; ++j) {
        const int3 o = c + int3(j & 3u, (j >> 2u) & 3u, j >> 4u) - 1;
        if (any(o < 0) || any(o >= HAIR_GRID)) continue;
        InterlockedMin(u_near[uint((o.z * HAIR_GRID + o.y) * HAIR_GRID + o.x)], near_key(cell_at(o), q, id.x));
    }
}

[numthreads(4, 4, 4)]
void cs_body_flood(uint3 id : SV_DispatchThreadID) {
    const float3 at = cell_at(int3(id));
    uint best = u_near[b_pass.x + (id.z * HAIR_GRID + id.y) * HAIR_GRID + id.x], last = best & 0xFFFFu;
    [loop] for (uint j = 0u; j < 27u; ++j) {
        const int3 o = int3(id) + (int3(j % 3u, (j / 3u) % 3u, j / 9u) - 1) * int(b_pass.z);
        if (any(o < 0) || any(o >= HAIR_GRID)) continue;
        const uint k = u_near[b_pass.x + uint((o.z * HAIR_GRID + o.y) * HAIR_GRID + o.x)];
        if (k == 0xFFFFFFFFu || (k & 0xFFFFu) == last) continue;
        last = k & 0xFFFFu;
        best = min(best, near_key(at, u_posed[last], last));
    }
    u_near[b_pass.y + (id.z * HAIR_GRID + id.y) * HAIR_GRID + id.x] = best;
}

[numthreads(4, 4, 4)]
void cs_body_resolve(uint3 id : SV_DispatchThreadID) {
    const uint k = b_pass.w > 0u ? u_near[b_pass.x + (id.z * HAIR_GRID + id.y) * HAIR_GRID + id.x] : 0xFFFFFFFFu;
    float4 o = float4(0.0f, 1.0f, 0.0f, 1.0f);
    if (k != 0xFFFFFFFFu) {
        const PosedPoint q = u_posed[k & 0xFFFFu];
        const float3 d = cell_at(int3(id)) - q.p.xyz;
        const float up = dot(d, q.n.xyz), l = length(d), side = up < 0.0f ? -1.0f : 1.0f;
        // Beside its point the plane is the skin; off to one side of it, past an
        // edge, only the distance is.
        const float off = smoothstep(0.7f, 1.6f, sqrt(max(l * l - up * up, 0.0f)) / h_grid.w);
        o.xyz = normalize(lerp(q.n.xyz, d * (side / max(l, 1e-5f)), off) + 1e-7f);
        o.w = lerp(up, side * l, off);
        // The head's own field is six times finer: where it is nearest, this one
        // stands aside.
        if (q.n.w > 0.5f) o.w = max(o.w, 0.02f);
    }
    u_body[id + uint3(0u, 0u, h_n2.z * HAIR_GRID)] = o;
}

// ---- the neighbours' velocity ---------------------------------------------------

[numthreads(64, 1, 1)]
void cs_vgrid_clear(uint3 id : SV_DispatchThreadID) {
    if (id.x < uint(HAIR_VGRID * HAIR_VGRID * HAIR_VGRID * 4)) u_vgrid[id.x] = 0;
}

float3 vgrid_x(float3 p) {
    const float cell = h_grid.w * float(HAIR_GRID) / float(HAIR_VGRID);
    return clamp((p - h_grid.xyz) / cell - 0.5f, 0.0f, float(HAIR_VGRID) - 1.001f);
}

[numthreads(64, 1, 1)]
void cs_vgrid_splat(uint3 id : SV_DispatchThreadID) {
    if (id.x >= h_n.z * h_n.y) return;
    const float3 p = u_guide[id.x * 3u].xyz, v = u_guide[id.x * 3u + 1u].xyz;
    const float3 x = vgrid_x(p);
    const uint3 i = uint3(x);
    const float3 f = x - float3(i);
    [unroll] for (uint k = 0u; k < 8u; ++k) {
        const uint3 d = uint3(k & 1u, (k >> 1u) & 1u, k >> 2u);
        const float3 w3 = lerp(1.0f - f, f, float3(d));
        const float w = w3.x * w3.y * w3.z;
        const uint3 c = i + d;
        const uint b = ((c.z * HAIR_VGRID + c.y) * HAIR_VGRID + c.x) * 4u;
        InterlockedAdd(u_vgrid[b], int(v.x * w * kVel));
        InterlockedAdd(u_vgrid[b + 1u], int(v.y * w * kVel));
        InterlockedAdd(u_vgrid[b + 2u], int(v.z * w * kVel));
        InterlockedAdd(u_vgrid[b + 3u], int(w * kVel));
    }
}

float4 vgrid_at(float3 p) {
    const float3 x = vgrid_x(p);
    const uint3 i = uint3(x);
    const float3 f = x - float3(i);
    float4 s = 0.0f;
    [loop] for (uint k = 0u; k < 8u; ++k) {
        const uint3 d = uint3(k & 1u, (k >> 1u) & 1u, k >> 2u);
        const float3 w3 = lerp(1.0f - f, f, float3(d));
        const uint3 c = i + d;
        const uint b = ((c.z * HAIR_VGRID + c.y) * HAIR_VGRID + c.x) * 4u;
        s += w3.x * w3.y * w3.z * float4(u_vgrid[b], u_vgrid[b + 1u], u_vgrid[b + 2u], u_vgrid[b + 3u]);
    }
    return s.w > 1.0f ? float4(s.xyz / s.w, 1.0f) : 0.0f;
}

// ---- the guides -------------------------------------------------------------------

groupshared float3 g_p[16 * 33];
groupshared float3 g_v[16 * 33];
groupshared float3 g_o[16 * 33];
groupshared float g_h[16 * 33];      // 1 lying on the body
groupshared float3 g_c[16 * 33];     // what keeping its length moved a point by

[numthreads(16, 1, 1)]
void cs_sim(uint3 id : SV_DispatchThreadID, uint lane : SV_GroupIndex) {
    const uint g = id.x, P = h_n.y;
    if (g >= h_n.z) return;
    const uint L = lane * HAIR_MAX_POINTS, base = g * P;
    const uint2 info = s_ginfo[g];
    const bool fresh = h_org_prev.w < 0.5f;
    const uint subs = h_sdf_n.z, sweeps = h_sdf_n.w;
    const float h = h_accel.w, wet = h_phys.z;
    // THE WATER IN IT. Soaked hair holds more than its own weight of water, and
    // most of that runs off early: the weight goes before the wet does. The springs
    // of the style and the air have that much more to move, and neither got any
    // stronger -- so it sinks out of its shape, flies less in a wind, and swings
    // late and long.
    const float mass = 1.0f + 1.6f * wet * sqrt(wet);
    uint i;
    [loop] for (i = 0u; i < P; ++i) {
        if (fresh) {
            const Bone b = skin_of(info, 1.0f);
            g_p[L + i] = bone_point(b, s_grest[base + i].xyz);
            g_v[L + i] = 0.0f;
        } else {
            g_p[L + i] = u_guide[(base + i) * 3u].xyz;
            g_v[L + i] = u_guide[(base + i) * 3u + 1u].xyz;
        }
    }
    const float wind = length(h_wind.xyz);
    const float3 up_wind = wind > 0.05f ? -h_wind.xyz / wind : float3(0.0f, 1.0f, 0.0f);
    [loop] for (uint s = 0u; s < subs; ++s) {
        const Bone b = skin_of(info, fresh ? 1.0f : float(s + 1u) / float(subs));
        // ---- forces
        [loop] for (i = 2u; i < P; ++i) {
            float3 p = g_p[L + i], v = g_v[L + i];
            g_o[L + i] = p;
            // Under the water: the hair is weightless and the water carries it.
            const float under = hair_under(p.y);
            // How much of the wind reaches it: the hair and the head upwind.
            const float thick = density_at(p + up_wind * 0.012f) + density_at(p + up_wind * 0.03f);
            const float open = lerp(0.06f, 1.0f, exp(-0.018f * min(thick, 300.0f)));
            const float3 w0 = (p + h_origin.xyz - floor(h_origin.xyz * (1.0f / 64.0f)) * 64.0f) * 7.0f;
            const float3 q = w0 - h_wind.xyz * (h_origin.w * 1.7f);
            const float3 turb = float3(vn(q), vn(q + 31.7f), vn(q + 67.3f));
            float3 air = (h_wind.xyz + turb * (wind * h_wind.w)) * open;
            const float heavy = lerp(mass, 1.0f, under);
            // ... and in strings it shows the air a fraction of itself.
            float drag = h_phys.x * lerp(1.0f, 0.4f, wet) / heavy;
            float3 acc = h_accel.xyz;
            [branch] if (under > 0.0f) {
                // THE WATER CARRIES IT. Hair is as heavy as water, near enough,
                // and so light that it goes where the water round it goes: past
                // the head, and in slow eddies the size of a head and of a hand,
                // each turning over in its own time.
                const float T = h_origin.w;
                const float3 e = w0 * (1.0f / 7.0f);
                const float3 ea = e * 3.1f + float3(0.23f, -0.17f, 0.11f) * T, eb = e * 8.3f + float3(-0.31f, 0.26f, 0.37f) * T;
                float3 water = h_flow.xyz + h_flow.w * (float3(vn(ea), 0.7f * vn(ea + 17.3f), vn(ea + 43.1f)) * 0.16f +
                                                        float3(vn(eb), vn(eb + 29.9f), vn(eb + 71.7f)) * 0.035f);
                // ... and it spreads: it drifts from where the hair is thick to
                // where it is not, with nothing pressing it together.
                const float d = 0.035f;
                const float3 g = float3(density_at(p + float3(d, 0, 0)) - density_at(p - float3(d, 0, 0)),
                                        density_at(p + float3(0, d, 0)) - density_at(p - float3(0, d, 0)),
                                        density_at(p + float3(0, 0, d)) - density_at(p - float3(0, 0, d)));
                water -= g * (0.13f / (length(g) + 60.0f));
                air = lerp(air, water, under);
                drag = lerp(drag, 22.0f, under);
                // What is left of its weight, less the air caught in it: it rises,
                // slowly. The head's own acceleration it feels as before.
                acc.y += under * (9.81f + 0.32f);
            }
            v += acc * h;
            v = lerp(air, v, exp(-drag * h));
            const float4 nb = vgrid_at(p);
            // Water ties neighbours together harder than air does: they share it.
            v = lerp(v, nb.xyz, nb.w * (1.0f - pow(abs(1.0f - lerp(lerp(h_phys.y, max(h_phys.y, 0.6f), wet), 0.75f, under)), h * 60.0f)));
            g_v[L + i] = v;
            g_p[L + i] = p + v * h;
        }
        g_p[L] = bone_point(b, s_grest[base].xyz);
        g_p[L + 1u] = bone_point(b, s_grest[base + 1u].xyz);
        g_o[L + 1u] = g_p[L + 1u];
        // ---- constraints, root to tip
        [loop] for (i = 0u; i < P; ++i) { g_c[L + i] = 0.0f; g_h[L + i] = 0.0f; }
        const float kb = 1.0f - exp(-(h_stiff.w * h) * (h_stiff.w * h) / float(sweeps));
        [loop] for (uint it = 0u; it < sweeps; ++it) {
            float4 turn = float4(0.0f, 0.0f, 0.0f, 1.0f);
            float3 r0 = g_p[L], r1 = g_p[L + 1u];     // the rest pose, where the head has it now
            [loop] for (i = 1u; i + 1u < P; ++i) {
                const float4 gr = s_grest[base + i];
                const float3 r2 = bone_point(b, s_grest[base + i + 1u].xyz);
                const float3 a = g_p[L + i - 1u], c = g_p[L + i];
                float3 n = g_p[L + i + 1u];
                // Bend: the rest segment carried down the strand's own frame.
                turn = normalize(qmul(qarc(qrot(turn, r1 - r0), c - a), turn));
                n = lerp(n, c + qrot(turn, r2 - r1), kb * (1.0f - 0.5f * max(hair_under(n.y), wet)));
                // Shape: towards where the groom would have it.
                const float t = float(i + 1u) / float(P - 1u);
                // A style is hair HANGING. Under water nothing hangs, so only the
                // roots still know it.
                const float in_w = hair_under(n.y);
                const float w = lerp(h_stiff.x, h_stiff.y, saturate(t / h_stiff.z)) * h *
                                // Soaked, it is heavy, and forgets how it was dressed.
                                lerp(rsqrt(mass) * lerp(1.0f, 0.5f, wet), 0.75f, in_w) *
                                (1.0f - in_w * smoothstep(0.0f, 0.35f, t) * 0.96f) * (1.0f - 0.45f * in_w);
                n = lerp(n, r2, 1.0f - exp(-w * w / float(sweeps)));
                // With the style let go, a chain folds up like a carpenter's rule. A
                // hair will not: it runs on much as it was going, and there is a
                // tightest curve it can make.
                [branch] if (in_w > 0.0f) {
                    const float3 d1 = normalize(c - a + 1e-7f), e0 = n - c;
                    const float el = max(length(e0), 1e-6f);
                    float3 d2 = normalize(lerp(e0 / el, d1, 0.025f * in_w) + 1e-7f);
                    const float cd = dot(d1, d2);
                    const float most = 0.40f;              // radians a joint
                    if (cd < cos(most)) {
                        const float3 side = d2 - d1 * cd;
                        d2 = d1 * cos(most) + side * (sin(most) / max(length(side), 1e-5f));
                    }
                    // Moved as a matter of shape and not as a blow: where it WAS goes
                    // with it. Counted as speed, it threw the hair about for good in
                    // water that stood still.
                    const float3 to = lerp(n, c + d2 * el, in_w);
                    g_o[L + i + 1u] += to - n;
                    n = to;
                }
                // Out of the body, then its own length again.
                g_h[L + i + 1u] = max(g_h[L + i + 1u], collide(n, 0.0015f + 0.002f * t));
                const float3 d = n - c, m = c + d * (gr.w * h_phys.w / max(length(d), 1e-6f));
                g_c[L + i + 1u] += m - n;
                g_p[L + i + 1u] = m;
                r0 = r1;
                r1 = r2;
            }
        }
        // ---- what that did to its speed. A length kept by moving only the outer
        // point makes that point massless, and its parent never feels the pull:
        // a chain of whips, which never comes to rest. So the parent's speed is
        // given the reaction (Mueller, Kim and Chentanez 2012, "Fast simulation
        // of inextensible hair and fur").
        [loop] for (i = 2u; i < P; ++i) {
            float3 p = g_p[L + i];
            const float hit = collide(p, 0.0012f);
            g_p[L + i] = p;
            float3 v = (p - g_o[L + i]) / h;
            if (i + 1u < P) v -= g_c[L + i + 1u] * (0.9f / h);
            // Lying on skin it does not coast, and being pushed clear is not a
            // throw: hair on a shoulder kept what the push gave it and twitched
            // there for good. Asked during the sweeps -- by now it IS clear.
            v *= lerp(1.0f, 0.25f, max(hit, g_h[L + i]));
            // In water its speed is the water's, and what holds its length and its
            // curve only moves it: a strand there has next to no momentum to be
            // given, and what the constraints lent it kept it writhing by itself.
            v = lerp(v, g_v[L + i], 0.92f * hair_under(p.y));
            const float sp = length(v);
            g_v[L + i] = sp > 6.0f ? v * (6.0f / sp) : v;
        }
    }
    // ---- each point's place, speed, and frame: the turn from bind space to here
    const Bone b1 = skin_of(info, 1.0f);
    const float4 qb = bone_quat(b1);
    float4 turn2 = float4(0.0f, 0.0f, 0.0f, 1.0f);
    [loop] for (i = 0u; i < P; ++i) {
        const uint j = min(i, P - 2u);
        const float3 rest = qrot(qb, s_grest[base + j + 1u].xyz - s_grest[base + j].xyz);
        turn2 = normalize(qmul(qarc(qrot(turn2, rest), g_p[L + j + 1u] - g_p[L + j]), turn2));
        u_guide[(base + i) * 3u] = float4(g_p[L + i], 0.0f);
        u_guide[(base + i) * 3u + 1u] = float4(g_v[L + i], 0.0f);
        u_guide[(base + i) * 3u + 2u] = qmul(turn2, qb);
    }
}

// ---- the strands ------------------------------------------------------------------

float3 rest_point(uint2 r, out float width) {
    width = float(r.y >> 16) * (1.0f / 65535.0f);
    return h_box.xyz + float3(r.x & 0xFFFFu, r.x >> 16, r.y & 0xFFFFu) * (h_box.w / 65535.0f);
}

// Under a hat a strand has no width, so nothing draws, shades or casts it; where a
// cap lets it out it lies close to the head, and stands off it again further down.
bool under_hat(inout float3 p) {
    const bool plane = any(h_hat.xyz != 0.0f);
    if (!plane && h_gap.w <= 0.0f) return false;
    const float3 q = to_bind(p);
    if (h_gap.w > 0.0f) {
        const float2 e = float2(q.x / h_gap.z, (q.y - h_gap.x) / h_gap.w);
        return q.z < h_gap.y || dot(e, e) > 1.0f;
    }
    const float below = h_hat.w - dot(q, h_hat.xyz);
    // By ovals round the head's own axis: the skull's field ends short of where long
    // hair stands.
    const float2 c = float2(q.x, q.z + 0.012f), e = c / float2(0.080f, 0.100f);
    const float r = length(e), most = 1.06f + 5.0f * max(below, 0.0f);   // hidden ones too, or the last seen is drawn out to them
    if (r > most) {
        const float2 in_ = c * (most / r - 1.0f);
        p += (h_inv0.xyz * in_.x + h_inv2.xyz * in_.y) * (h_phys.w * h_phys.w);
    }
    return below < 0.0f || (q.y > h_gap.z && abs(q.z - h_gap.x) < h_gap.y && abs(q.x) > 0.045f);
}

[numthreads(64, 1, 1)]
void cs_strands(uint3 id : SV_DispatchThreadID, uint3 grp : SV_GroupID, uint gi : SV_GroupIndex) {
    const uint x = (grp.y * 16384u + grp.x) * 64u + gi, P = h_n.y;
    const uint s = x / P, i = x - s * P;
    if (s >= h_n.x) return;
    const uint4 info = s_info[s];
    float width;
    const float3 r = rest_point(s_rest[x], width);
    if (i == 0u) {
        float3 root = bone_point(skin_of(info.zw, 1.0f), r);
        if (under_hat(root)) width = 0.0f;
        u_pos[x] = float4(root, width);
        return;
    }
    const uint3 g = uint3(info.x & 0xFFFFu, info.x >> 16, info.y & 0xFFFFu);
    float3 w = float3((info.y >> 16) & 255u, info.y >> 24, 0.0f) * (1.0f / 255.0f);
    w.z = saturate(1.0f - w.x - w.y);
    // WET hair hangs in strings: each strand gives itself to one guide and is
    // drawn in to it, more towards the tip.
    // In the AIR: it is the water's skin that draws them together, and under it
    // they come apart again and wider than they grew.
    const float t = float(i) / float(P - 1u);
    const float under = hair_under(u_guide[(g.x * P + i) * 3u].y), wet = h_phys.z * (1.0f - under);
    // Under water too it follows ONE, for another reason: with the style let go the
    // three part company, and a strand strung between them is pulled into kinks.
    w = lerp(w, float3(1.0f, 0.0f, 0.0f), max(wet * 0.85f, under) * smoothstep(0.0f, 0.5f, t));
    const float draw_in = h_phys.w * (1.0f - 0.72f * wet * smoothstep(0.05f, 0.7f, t)) * (1.0f + 0.2f * under * smoothstep(0.1f, 0.8f, t));
    float3 p = 0.0f;
    [unroll] for (uint k = 0u; k < 3u; ++k) {
        const uint q = g[k] * P + i;
        const float3 d = r - s_grest[q].xyz;
        float4 f = u_guide[q * 3u + 2u];
        [branch] if (under > 0.0f && k == 0u) {
            // A wave stands off its guide by centimetres, so where the guide turns
            // from joint to joint the wave is thrown about: turn it by the frames
            // for a way either side.
            const uint b = g[k] * P;
            [loop] for (uint j = 1u; j <= 3u; ++j) {
                const float4 u = u_guide[(b + min(i + j, P - 1u)) * 3u + 2u], l = u_guide[(b + max(i, j) - j) * 3u + 2u];
                f += (dot(f, u) < 0.0f ? -u : u) + (dot(f, l) < 0.0f ? -l : l);
            }
            f = normalize(f);
        }
        p += w[k] * (u_guide[q * 3u].xyz + qrot(f, d) * draw_in);
    }
    // It stands off its guides by up to centimetres, and they alone were kept out.
    // Each by its own hair's breadth, or a lock laid on a shoulder is a decal on it.
    collide(p, h_phys.w * smoothstep(0.0f, 0.25f, t) * (0.0008f + 0.0035f * hair_rand(s * 2654435761u)));
    if (under_hat(p)) width = 0.0f;   // apart: it moves p
    u_pos[x] = float4(p, width);
}

// ---- the density volume -------------------------------------------------------------

[numthreads(64, 1, 1)]
void cs_dens_clear(uint3 id : SV_DispatchThreadID) {
    if (id.x < uint(HAIR_GRID * HAIR_GRID * HAIR_GRID)) u_grid[id.x] = 0;
}

// Up to 6,000 of the drawn strands stand for them all.
[numthreads(64, 1, 1)]
void cs_dens_splat(uint3 id : SV_DispatchThreadID) {
    const uint P = h_n.y, n = min(h_n.x, 6000u);
    const uint s = id.x / P, i = id.x - s * P;
    if (s >= n || i + 1u >= P) return;
    const float4 a = u_pos[id.x], b = u_pos[id.x + 1u];
    const float3 p = 0.5f * (a.xyz + b.xyz);
    const float area = length(b.xyz - a.xyz) * h_org_cam.w * 0.5f * (a.w + b.w) * (float(h_n.x) / float(n));
    const float per_m = area / (h_grid.w * h_grid.w * h_grid.w);
    const float3 x = clamp((p - h_grid.xyz) / h_grid.w - 0.5f, 0.0f, float(HAIR_GRID) - 1.001f);
    const uint3 c = uint3(x);
    const float3 f = x - float3(c);
    [unroll] for (uint k = 0u; k < 8u; ++k) {
        const uint3 d = uint3(k & 1u, (k >> 1u) & 1u, k >> 2u);
        const float3 w3 = lerp(1.0f - f, f, float3(d));
        const uint3 q = c + d;
        InterlockedAdd(u_grid[(q.z * HAIR_GRID + q.y) * HAIR_GRID + q.x], int(per_m * w3.x * w3.y * w3.z * kDens + 0.5f));
    }
}

[numthreads(4, 4, 4)]
void cs_dens_resolve(uint3 id : SV_DispatchThreadID) {
    float d = float(u_grid[(id.z * HAIR_GRID + id.y) * HAIR_GRID + id.x]) * (1.0f / kDens);
    const float3 p = h_grid.xyz + (float3(id) + 0.5f) * h_grid.w;
    float3 n;
    // The skull, and the neck and shoulders: solid, from a cell inside them, so
    // the roots lying on them are not in it.
    float in_ = sdf_at(p, n);
    in_ = min(in_, body_at(p).w);
    if (in_ < -0.9f * h_grid.w) d += kSolid;
    u_density[id + uint3(0u, 0u, h_n2.z * HAIR_GRID)] = d;
}
