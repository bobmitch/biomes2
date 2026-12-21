// ---------------------------------------------------------------------------
// Wakes, ripples and splashes (docs/adr-026-water-interaction.md, phase 1):
// the sea's THIRD layer, a 512^2 field of 0.25 m texels -- 128 m -- centred on
// the camera, stored TOROIDALLY (world texel w lives at index w mod N, the
// trample map's rule), and solved EXACTLY in Fourier space.
//
// Linear water waves over still water, per wavenumber k (|k| = k), height h
// and the surface velocity potential phi:
//     dh^/dt   =  sigma phi^          sigma = k tanh(k D)
//     dphi^/dt = -g h^ - p^ / rho     (p: pressure on the surface -- the source)
// whose exact solution over a step dt is a rotation by omega = sqrt(g sigma):
//     h'   = h cos(w dt) + (sigma / w) phi sin(w dt)
//     phi' = phi cos(w dt) - (g / w) h sin(w dt)
// (Tessendorf's eWave exponential integrator). Every wavelength travels at its
// OWN speed, exactly, at any frame time -- which is what draws a Kelvin wake:
// the V behind a moving hull is not drawn by anyone, it is deep-water waves of
// different lengths falling out of step. A solver whose waves all travel at
// one speed draws a shock cone instead (`mode` 1, the test's mutant).
//
// A frame:
//   cs_prepare   spatial: clear what scrolled in (and its depth, from the
//                field), the land and the sponge round the edge, the sources
//                (pressure on phi, impulses on h); pack h + i phi
//   cs_fwd_rows / cs_fwd_cols    the forward FFT
//   cs_rotate    the rotation and the damping per wavenumber; the new
//                spectrum and its gradient i k h
//   cs_inv_rows / cs_inv_cols    the inverse FFTs: h + i phi back into the
//                state, and (h, dh/dx, dh/dz) into the texture the sea reads
//
// Beside the waves, TURBULENCE -- what a hull, a swimmer or a splash leaves
// in the water that is not a wave: two amounts per texel, kept in the
// spatial domain only (it is carried by nothing and spreads slowly sideways):
//   x WHITE WATER, gone in a few seconds: the stern's froth and a splash;
//   y the SLICK, lasting most of a minute: the lane where the wind's ripples
//     have been flattened, which is what shows a wake from far off.
// Ping-ponged (g_turb_in last frame's, g_turb_out this frame's) so each texel
// can read its neighbours to spread.
//
// The FFT is periodic over the window by construction, which is exactly what a
// toroidal store is: the solver never knows where the window is.
// ---------------------------------------------------------------------------

#include "engine/field/real_field.hlsl"

#define WK_N 512u
#define WK_HALF 256
#define WK_SOURCES 64

cbuffer WakeConstants : register(b0) {
    int2  origin;        // the window's middle, in world texels
    int2  prev_origin;   // ... last frame's
    float dt;  float sea_level;  float texel;  uint reset;
    float damp0;  float damp1;  float depth_d;  uint mode;   // mode 1: non-dispersive (omega = mutant_c k)
    float mutant_c;  uint nsrc;  float sponge;  float scale;   // sponge in texels; scale = 1 / N^2
    float4 turb_k;              // what white water and the slick keep a frame; the spread (D dt / texel^2)
    float4 band;                // k under which, and over which, this window carries nothing; tension / rho; levels
    float4 levels;              // phase 6: the depths the waves are evolved at, shallowest first
    float4 test;                // x: a depth everywhere instead of the world's (--wake-test; 0 none)
    float4 src_a[WK_SOURCES];   // x, z, half length along the heading, half width across
    float4 src_b[WK_SOURCES];   // heading x, z; pressure head (m); impulse (m of height, this frame)
    float4 src_c[WK_SOURCES];   // turbulence stirred in: per second, and at once (this frame)
};

RWStructuredBuffer<float2> g_state : register(u0);   // h, phi: the field between frames
RWStructuredBuffer<float2> g_a     : register(u1);   // 2 complex fields a depth level, scratch
RWStructuredBuffer<float2> g_b     : register(u2);   // 2 complex fields a depth level, scratch
RWStructuredBuffer<float>  g_depth : register(u3);   // metres of GENERATED water under each texel
RWTexture2DArray<float4>   g_out   : register(u4);   // [0] h, dh/dx, dh/dz, 0; [1] white water, slick, 0, 0
RWStructuredBuffer<float2> g_turb_in  : register(u5);   // last frame's turbulence (white, slick)
RWStructuredBuffer<float2> g_turb_out : register(u6);   // this frame's

uint at(uint f, uint x, uint y) { return (f * WK_N + y) * WK_N + x; }

float2 cmul(float2 a, float2 b) { return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x); }

// The world texel index i holds now: the one in the window that is i mod N.
int world_texel(int i, int o) {
    const int base = o - WK_HALF;
    const int r = ((i - base) % int(WK_N) + int(WK_N)) % int(WK_N);
    return base + r;
}

[numthreads(8, 8, 1)]
void cs_prepare(uint3 id : SV_DispatchThreadID) {
    const uint x = id.x, y = id.y;
    if (x >= WK_N || y >= WK_N) return;
    const uint idx = y * WK_N + x;
    const int wx = world_texel(int(x), origin.x), wz = world_texel(int(y), origin.y);
    float2 s = g_state[idx];
    float dep = g_depth[idx];
    // Turbulence spreads a little sideways (a diffusion step against last
    // frame's, neighbours by index -- world neighbours, the store being
    // toroidal -- and none across the seam, where they are fresh).
    float2 tb = g_turb_in[idx];
    {
        const uint xm = (x + WK_N - 1u) & (WK_N - 1u), xp = (x + 1u) & (WK_N - 1u);
        const uint ym = (y + WK_N - 1u) & (WK_N - 1u), yp = (y + 1u) & (WK_N - 1u);
        const float2 lap = g_turb_in[y * WK_N + xm] + g_turb_in[y * WK_N + xp] +
                           g_turb_in[ym * WK_N + x] + g_turb_in[yp * WK_N + x] - 4.0f * tb;
        tb = (tb + turb_k.z * lap) * turb_k.xy;
    }
    // Scrolled in (or the first frame): a texel the window did not hold last
    // frame starts still, and learns how deep the water under it is.
    const bool fresh = reset != 0u || wx < prev_origin.x - WK_HALF || wx >= prev_origin.x + WK_HALF ||
                       wz < prev_origin.y - WK_HALF || wz >= prev_origin.y + WK_HALF;
    const float2 c = (float2(wx, wz) + 0.5f) * texel;
    if (fresh) {
        s = float2(0.0f, 0.0f);
        tb = float2(0.0f, 0.0f);
        const float r = sqrt(c.x * c.x + c.y * c.y) / w_radius;
        dep = test.x > 0.0f ? test.x : sea_level - real_terrain_height(c.x, c.y, r, 0.0f);
        g_depth[idx] = dep;
    }
    // The sources: pressure on phi (a floating thing presses the water down by
    // its weight, so a MOVING one makes a wake), and an impulse on h (a body
    // going in fast).
    for (uint k = 0u; k < nsrc; ++k) {
        const float4 a = src_a[k];
        const float4 b = src_b[k];
        const float2 d = c - a.xy;
        if (abs(d.x) > a.z + a.w || abs(d.y) > a.z + a.w) continue;
        const float al = dot(d, b.xy) / a.z;
        const float ac = (d.x * -b.y + d.y * b.x) / a.w;
        const float q = al * al + ac * ac;
        if (q >= 1.0f) continue;
        const float p = (1.0f - q) * (1.0f - q);
        s.y -= 9.81f * b.z * p * dt;
        s.x -= b.w * p;
        const float st = (src_c[k].x * dt + src_c[k].y) * p;
        tb += float2(st, st);
    }
    // The land: no water, no waves (a shore absorbs, a little reflects).
    // Only the last few centimetres: this ran over 40 cm, which multiplied
    // every wave in knee-deep water down a little every frame -- and a
    // little every frame is nothing within a second -- so the shallows,
    // where a player wades and most splashes happen, had no wakes at all.
    const float wet = saturate(dep / 0.06f);
    s *= wet;
    tb = min(tb * wet, float2(1.5f, 1.2f));
    g_turb_out[idx] = tb;
    // The sponge round the edge, so nothing wraps round to the far side.
    const int ex = min(wx - (origin.x - WK_HALF), origin.x + WK_HALF - 1 - wx);
    const int ez = min(wz - (origin.y - WK_HALF), origin.y + WK_HALF - 1 - wz);
    const float e = saturate(float(min(ex, ez)) / sponge);
    s *= 1.0f - 0.2f * (1.0f - e) * (1.0f - e);
    g_state[idx] = s;
    g_a[at(0u, x, y)] = s;   // h + i phi
}

// --- 512-point FFTs, radix 2, in group memory -------------------------------

groupshared float2 s_f[2][WK_N];

uint bitrev9(uint v) { return reversebits(v) >> 23u; }

// All 256 threads of a group, s_f loaded in bit-reversed order. `sgn` -1 is
// forward, +1 inverse; `nf` the fields to transform (1 or 2).
void fft_shared(uint t, uint nf, float sgn) {
    [unroll] for (uint span = 1u; span < WK_N; span <<= 1u) {
        GroupMemoryBarrierWithGroupSync();
        const uint j = t & (span - 1u);
        const uint i0 = ((t - j) << 1u) + j;
        const uint i1 = i0 + span;
        float sw, cw;
        sincos(3.14159265f * float(j) / float(span), sw, cw);
        const float2 w = float2(cw, sgn * sw);
        [unroll] for (uint f = 0u; f < 2u; ++f) {
            if (f < nf) {
                const float2 a = s_f[f][i0];
                const float2 b = cmul(s_f[f][i1], w);
                s_f[f][i0] = a + b;
                s_f[f][i1] = a - b;
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
}

// One group per row (y).
[numthreads(256, 1, 1)]
void cs_fwd_rows(uint3 g : SV_GroupID, uint t : SV_GroupThreadID) {
    const uint y = g.x;
    s_f[0][bitrev9(t)] = g_a[at(0u, t, y)];
    s_f[0][bitrev9(t + 256u)] = g_a[at(0u, t + 256u, y)];
    fft_shared(t, 1u, -1.0f);
    g_b[at(0u, t, y)] = s_f[0][t];
    g_b[at(0u, t + 256u, y)] = s_f[0][t + 256u];
}

// One group per column (x).
[numthreads(256, 1, 1)]
void cs_fwd_cols(uint3 g : SV_GroupID, uint t : SV_GroupThreadID) {
    const uint x = g.x;
    s_f[0][bitrev9(t)] = g_b[at(0u, x, t)];
    s_f[0][bitrev9(t + 256u)] = g_b[at(0u, x, t + 256u)];
    fft_shared(t, 1u, -1.0f);
    g_a[at(0u, x, t)] = s_f[0][t];
    g_a[at(0u, x, t + 256u)] = s_f[0][t + 256u];
}

[numthreads(8, 8, 1)]
void cs_rotate(uint3 id : SV_DispatchThreadID) {
    const uint x = id.x, y = id.y;
    if (x >= WK_N || y >= WK_N) return;
    const float dk = 6.2831853f / (float(WK_N) * texel);
    const float kx = dk * float(x < WK_N / 2u ? int(x) : int(x) - int(WK_N));
    const float kz = dk * float(y < WK_N / 2u ? int(y) : int(y) - int(WK_N));
    const float k = sqrt(kx * kx + kz * kz);
    const float2 S = g_a[at(0u, x, y)];
    const float2 Sm = g_a[at(0u, (WK_N - x) & (WK_N - 1u), (WK_N - y) & (WK_N - 1u))];
    // Two real fields packed in one complex one: h^ = (S + conj S(-k)) / 2,
    // phi^ = (S - conj S(-k)) / 2i.
    const float2 cSm = float2(Sm.x, -Sm.y);
    const float2 H = 0.5f * (S + cSm);
    const float2 dd = 0.5f * (S - cSm);
    const float2 P = float2(dd.y, -dd.x);   // dd / i
    // THE DEPTHS (phase 6): the same spectrum evolved at each depth level --
    // Jeschke & Wojtan's interpolation: a wave over a shelf goes as the water
    // under it says, which no single dispersion relation can give, and
    // cs_blend picks per texel between the two levels that bracket it.
    const uint nlev = uint(band.w);
    [loop] for (uint l = 0u; l < nlev; ++l) {
        float2 H2 = float2(0.0f, 0.0f), P2 = float2(0.0f, 0.0f);
        // The mean and the Nyquist lines carry nothing (a mean height is sea
        // level's business; a Nyquist mode has no Hermitian partner).
        // THE BAND (phase 3): the coarse window carries nothing under the split
        // wavelength and the fine one nothing over it, so the two sum to one
        // spectrum. A hard edge, which leaves every mode inside it untouched.
        if (k > 1e-6f && x != WK_N / 2u && y != WK_N / 2u && k >= band.x && k < band.y) {
            // The restoring force: gravity, and at a few centimetres SURFACE
            // TENSION as well (dphi/dt = -(g + T k^2 / rho) h), which is what
            // makes a capillary ripple outrun a longer one.
            const float geff = 9.81f + band.z * k * k;
            float sigma, w;
            if (mode == 1u) {
                w = mutant_c * k;
                sigma = w * w / geff;
            } else {
                const float kd = k * levels[l];
                sigma = k * (kd > 9.0f ? 1.0f : tanh(kd));
                w = sqrt(geff * sigma);
            }
            float sw, cw;
            sincos(w * dt, sw, cw);
            const float decay = exp(-(damp0 + damp1 * k * k) * dt) * scale;
            H2 = (H * cw + P * (sigma / w * sw)) * decay;
            P2 = (P * cw - H * (geff / w * sw)) * decay;
        }
        // h + i phi, and the gradient i kx h + i (i kz h).
        g_b[at(2u * l, x, y)] = float2(H2.x - P2.y, H2.y + P2.x);
        g_b[at(2u * l + 1u, x, y)] = float2(-kx * H2.y - kz * H2.x, kx * H2.x - kz * H2.y);
    }
}

// One group per row (x) and depth level (y): its two fields.
[numthreads(256, 1, 1)]
void cs_inv_rows(uint3 g : SV_GroupID, uint t : SV_GroupThreadID) {
    const uint y = g.x, f0 = 2u * g.y;
    [unroll] for (uint f = 0u; f < 2u; ++f) {
        s_f[f][bitrev9(t)] = g_b[at(f0 + f, t, y)];
        s_f[f][bitrev9(t + 256u)] = g_b[at(f0 + f, t + 256u, y)];
    }
    fft_shared(t, 2u, 1.0f);
    [unroll] for (uint f2 = 0u; f2 < 2u; ++f2) {
        g_a[at(f0 + f2, t, y)] = s_f[f2][t];
        g_a[at(f0 + f2, t + 256u, y)] = s_f[f2][t + 256u];
    }
}

// One group per column (x) and depth level (y): each level's spatial fields
// into g_b, for cs_blend.
[numthreads(256, 1, 1)]
void cs_inv_cols(uint3 g : SV_GroupID, uint t : SV_GroupThreadID) {
    const uint x = g.x, f0 = 2u * g.y;
    [unroll] for (uint f = 0u; f < 2u; ++f) {
        s_f[f][bitrev9(t)] = g_a[at(f0 + f, x, t)];
        s_f[f][bitrev9(t + 256u)] = g_a[at(f0 + f, x, t + 256u)];
    }
    fft_shared(t, 2u, 1.0f);
    if (uint(band.w) <= 1u) {
        // One depth (the fine window, or --no-wake-depth): nothing to blend,
        // so the state and the texture straight from here, as before phase 6.
        [unroll] for (uint h = 0u; h < 2u; ++h) {
            const uint y = t + h * 256u;
            const float2 s = s_f[0][y];
            g_state[y * WK_N + x] = s;
            g_out[uint3(x, y, 0u)] = float4(s.x, s_f[1][y].x, s_f[1][y].y, 0.0f);
            g_out[uint3(x, y, 1u)] = float4(g_turb_out[y * WK_N + x], 0.0f, 0.0f);
        }
        return;
    }
    [unroll] for (uint f2 = 0u; f2 < 2u; ++f2) {
        g_b[at(f0 + f2, x, t)] = s_f[f2][t];
        g_b[at(f0 + f2, x, t + 256u)] = s_f[f2][t + 256u];
    }
}

// Each texel takes the two depth levels that bracket its own water, by the
// log of the depth (phase 6), and writes the state and the texture the sea
// reads. Field 0 of a level is h + i phi and field 1 dh/dx + i dh/dz: each
// complex value is two real fields, and both halves are kept.
[numthreads(8, 8, 1)]
void cs_blend(uint3 id : SV_DispatchThreadID) {
    const uint x = id.x, y = id.y;
    if (x >= WK_N || y >= WK_N) return;
    const uint idx = y * WK_N + x;
    const uint nlev = uint(band.w);
    uint l0 = 0u;
    float wt = 0.0f;
    if (nlev > 1u) {
        const float d = clamp(g_depth[idx], levels[0], levels[nlev - 1u]);
        [loop] for (uint l = 0u; l + 1u < nlev; ++l)
            if (d >= levels[l]) l0 = l;
        l0 = min(l0, nlev - 2u);
        wt = saturate(log2(d / levels[l0]) / log2(levels[l0 + 1u] / levels[l0]));
    }
    const uint l1 = nlev > 1u ? l0 + 1u : 0u;
    const float2 s = lerp(g_b[at(2u * l0, x, y)], g_b[at(2u * l1, x, y)], wt);
    const float2 gr = lerp(g_b[at(2u * l0 + 1u, x, y)], g_b[at(2u * l1 + 1u, x, y)], wt);
    g_state[idx] = s;
    g_out[uint3(x, y, 0u)] = float4(s.x, gr.x, gr.y, 0.0f);
    g_out[uint3(x, y, 1u)] = float4(g_turb_out[idx], 0.0f, 0.0f);
}
